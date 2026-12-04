enum { BIND_IMPORT, BIND_EXPORT, BIND_USE, BIND_SELECT_TYPE, BIND_SELECT_FUNCTION };

typedef struct {
    Token *tokens;
    size_t pos, count;
    const char *file;
} Cursor;

static Cursor cursor(Compiler *c) { return (Cursor){c->tokens, c->pos, c->token_count, c->file}; }
static void seek(Compiler *c, Cursor p) {
    c->tokens = p.tokens;
    c->pos = p.pos;
    c->token_count = p.count;
    c->file = p.file;
}

static Text *read_source(Compiler *c, Text *path) {
    Read r;
    ion_read(&r, path);
    if (r.code) syntax(c, format(c, "%s: %s", path->bytes, r.message->bytes));
    if (memchr(r.value->bytes, 0, r.value->header.len)) syntax(c, "unexpected NUL in source");
    return r.value;
}

static Text *canonical_source(Compiler *c, Text *path) {
    Read canonical;
    ion_canonical(&canonical, path);
    if (canonical.code) syntax(c, format(c, "cannot resolve source path %s", path->bytes));
    return canonical.value;
}

static int is_manifest_path(Text *path) {
    return eq((const char *)ion_path_basename(path)->bytes, "ion.json");
}

typedef struct Property {
    struct Property *next;
    const char *name;
    size_t first, end;
} Property;

static void json_value(Compiler *c, unsigned depth) {
    if (depth > 256) syntax(c, "JSON nesting exceeds 256 levels");
    if (at(c, "{") || at(c, "[")) {
        int object = take(c, "{");
        if (!object) need(c, "[");
        const char *end = object ? "}" : "]";
        if (take(c, end)) return;
        do {
            if (object) {
                decode(c, word(c));
                ++c->pos;
                need(c, ":");
            }
            json_value(c, depth + 1);
        } while (take(c, ","));
        need(c, end);
        return;
    }
    const char *s = word(c);
    if (*s == '"') decode(c, s);
    else if (!eq(s, "true") && !eq(s, "false") && !eq(s, "null")) {
        take(c, "-");
        s = word(c);
        if (!digit((unsigned char)*s)) syntax(c, "expected JSON value");
        if (*s++ == '0' && digit((unsigned char)*s)) syntax(c, "invalid JSON number");
        while (digit((unsigned char)*s)) ++s;
        if (*s == '.') {
            if (!digit((unsigned char)*++s)) syntax(c, "invalid JSON fraction");
            while (digit((unsigned char)*s)) ++s;
        }
        if (*s == 'e' || *s == 'E') {
            ++s;
            if (*s == '-' || *s == '+') ++s;
            if (!digit((unsigned char)*s)) syntax(c, "invalid JSON exponent");
            while (digit((unsigned char)*s)) ++s;
        }
        if (*s) syntax(c, "invalid JSON number");
    }
    ++c->pos;
}

static Property *json_object(Compiler *c) {
    need(c, "{");
    Property *fields = NULL;
    if (take(c, "}")) return fields;
    do {
        Text *key = decode(c, word(c));
        if (memchr(key->bytes, 0, key->header.len)) syntax(c, "invalid JSON object key");
        ++c->pos;
        need(c, ":");
        Property *p = arena(c, sizeof *p);
        p->name = (const char *)key->bytes;
        p->first = c->pos;
        json_value(c, 0);
        p->end = c->pos;
        p->next = fields;
        fields = p;
    } while (take(c, ","));
    need(c, "}");
    return fields;
}

static Property *property(Property *fields, const char *id) {
    for (; fields; fields = fields->next) if (eq(fields->name, id)) return fields;
    return NULL;
}

static Text *field_text(Compiler *c, Property *fields, const char *id, Text *fallback) {
    Property *p = property(fields, id);
    if (!p) return fallback;
    Cursor save = cursor(c);
    c->pos = p->first;
    if (*word(c) != '"') syntax(c, "expected JSON string");
    Text *t = decode(c, word(c));
    if (memchr(t->bytes, 0, t->header.len)) syntax(c, "unexpected NUL in project metadata");
    seek(c, save);
    return t;
}

static Strings *field_strings(Compiler *c, Property *fields, const char *id, Text *dir) {
    Property *p = property(fields, id);
    if (!p) return NULL;
    Cursor save = cursor(c);
    c->pos = p->first;
    need(c, "[");
    Strings *items = ion_args_new();
    if (!take(c, "]")) {
        do {
            Text *value = decode(c, word(c));
            if (!value->header.len || memchr(value->bytes, 0, value->header.len))
                syntax(c, format(c, "%s requires nonempty strings without NUL", id));
            ++c->pos;
            if (dir) {
                value = ion_path_join(dir, value);
                if (value->bytes[0] == '-' || value->bytes[0] == '@')
                    value = ion_path_join(from("."), value);
            }
            ion_args_push(items, value);
        } while (take(c, ","));
        need(c, "]");
    }
    seek(c, save);
    return items;
}

static Binding *binding(Module *m, const char *id, int kind) {
    for (Binding *b = m->bindings; b; b = b->next)
        if ((kind < 0 || b->kind == kind) && eq(b->name, id)) return b;
    return NULL;
}

static Nominal *named_type(Module *m, const char *name) {
    for (Nominal *t = m->types; t; t = t->next) if (eq(t->name,name)) return t;
    return NULL;
}

static int nominal_kind(const char *op) {
    return eq(op,"class") ? TY_CLASS : eq(op,"struct") ? TY_STRUCT : eq(op,"enum") ? TY_ENUM : -1;
}

static void skip_body(Compiler *c) {
    need(c,"{");
    unsigned braces = 1;
    while (braces) {
        if (!*word(c)) syntax(c,"unterminated declaration");
        if (at(c,"{")) ++braces;
        if (at(c,"}")) --braces;
        ++c->pos;
    }
}

static void skip_header(Compiler *c) {
    while (*word(c) && !at(c,"{") && !at(c,";") && !at(c,"}")) ++c->pos;
    skip_body(c);
}

static Binding **add_binding(Compiler *c, Module *m, Binding **last, Binding value) {
    if (!last) return NULL;
    if (binding(m,value.name,-1) || named_type(m,value.name))
        syntax(c,format(c,"duplicate binding %s",value.name));
    Binding *b = arena(c,sizeof *b);
    *b = value;
    *last = b;
    return &b->next;
}

static Binding **read_binding(Compiler *c, Module *m, Binding **last, int public) {
    size_t position = c->pos;
    int kind = take(c,"export") ? BIND_EXPORT : take(c,"import") ? BIND_IMPORT : BIND_USE;
    if (kind == BIND_USE) need(c,"use");
    const char *path = kind == BIND_EXPORT ? identifier(c) : qualified(c);
    if (kind == BIND_IMPORT && take(c,"{")) {
        do {
            const char *name = identifier(c);
            int selection = take(c,"(") ? BIND_SELECT_FUNCTION : BIND_SELECT_TYPE;
            if (selection == BIND_SELECT_FUNCTION) need(c,")");
            last = add_binding(c,m,last,(Binding){.name = name, .path = path, .position = position,
                .kind = selection, .public = public});
        } while (take(c,",") && !at(c,"}"));
        need(c,"}");
    } else {
        const char *name = kind != BIND_EXPORT && take(c,"as") ? identifier(c) : binding_name(path);
        last = add_binding(c,m,last,(Binding){.name = name, .path = path, .position = position,
            .kind = kind, .public = public});
    }
    finish(c);
    return last;
}

static Module *load_module(Compiler *c, Package *pkg, Text *path, unsigned depth) {
    if (depth > 256) syntax(c, "module nesting exceeds 256 levels");
    Text *identity = canonical_source(c, path);
    for (Module *m = c->modules; m; m = m->next) {
        if (m->package == pkg && !ion_compare(m->path, identity)) {
            if (m->active) syntax(c, format(c, "cyclic module: %s", path->bytes));
            return m;
        }
    }
    Cursor save = cursor(c);
    Module *m = arena(c, sizeof *m);
    *m = (Module){.next = c->modules, .package = pkg, .path = identity, .id = ++c->module_id, .active = 1};
    c->modules = m;
    c->file = (const char *)identity->bytes;
    c->tokens = NULL;
    m->tokens = tokenize(c, read_source(c, identity), &m->count);
    seek(c, (Cursor){m->tokens, 0, m->count, (const char *)identity->bytes});
    Binding **last_binding = &m->bindings;
    Nominal **last_type = &m->types;
    while (*word(c)) {
        int public = take(c, "public");
        size_t start = c->pos;
        const char *op = word(c);
        if (take(c, "extern")) {
            while (*word(c) && !at(c, ";") && !at(c, "{") && !at(c, "}")) ++c->pos;
            need(c, ";");
            continue;
        }
        int nominal = nominal_kind(op);
        if (nominal >= 0) {
            ++c->pos;
            const char *name = identifier(c);
            if (named_type(m,name) || binding(m,name,-1) || scalar_kind(name) >= 0 ||
                eq(name,"result") || eq(name,"fn") || eq(name,"strings") || eq(name,"auto") || eq(name,"mut") ||
                eq(name,"ok") || eq(name,"error") || eq(name,"this") || eq(name,"super"))
                syntax(c,format(c,"duplicate or reserved type name %s",name));
            for (int k = TY_ARRAY; k <= TY_MAP; ++k)
                if (eq(name,type_names[k])) syntax(c,format(c,"reserved type name %s",name));
            Nominal *t = arena(c,sizeof *t);
            *t = (Nominal){.name = name, .module = m, .public = public, .start = start,
                .layout = format(c,"%%ion.type.%u.%s",m->id,name),
                .vtable = format(c,"@ion.vtable.%u.%s",m->id,name)};
            t->type = (Type){.kind = nominal, .nominal = t};
            *last_type = t;
            last_type = &t->next;
            skip_header(c);
            continue;
        }
        if (eq(op, "export") || eq(op, "import") || eq(op, "use")) {
            last_binding = read_binding(c,m,last_binding,public);
            continue;
        }
        skip_header(c);
    }
    size_t len = identity->header.len;
    if (len < 4 || strcmp((const char *)identity->bytes + len - 4, ".ion"))
        syntax(c, "source path must end in .ion");
    Text *dir = ion_from_bytes((const char *)identity->bytes, len - 4);
    if (!pkg->root) {
        pkg->root = m;
        dir = ion_path_parent(identity);
    }
    for (Binding *b = m->bindings; b; b = b->next) {
        if (b->kind == BIND_EXPORT) {
            Text *child = ion_concat(ion_path_join(dir, from(b->path)), from(".ion"));
            b->module = load_module(c, pkg, child, depth + 1);
        }
    }
    m->active = 0;
    seek(c, save);
    return m;
}

static Package *load_package(Compiler *c, Text *manifest, int root, unsigned depth) {
    if (depth > 256) syntax(c, "package nesting exceeds 256 levels");
    Text *identity = canonical_source(c, manifest);
    for (Package *p = c->packages; p; p = p->next) {
        if (p->manifest && !ion_compare(p->manifest, identity)) {
            if (p->active) syntax(c, format(c, "package cycle: %s", manifest->bytes));
            return p;
        }
    }
    Cursor save = cursor(c);
    Package *p = arena(c, sizeof *p);
    p->next = c->packages;
    p->manifest = identity;
    p->active = 1;
    c->packages = p;
    c->file = (const char *)identity->bytes;
    c->tokens = NULL;
    Token *tokens = tokenize(c, read_source(c, identity), &c->token_count);
    seek(c, (Cursor){tokens, 0, c->token_count, (const char *)identity->bytes});
    Property *fields = json_object(c);
    if (*word(c)) syntax(c, "trailing data after JSON object");
    /* Resolve manifest-relative paths from the original spelling. Windows
       extended canonical paths cannot contain / or relative components. */
    Text *dir = ion_path_parent(manifest);
    p->c_inputs = field_strings(c, fields, "c_inputs", dir);
    p->c_link = field_strings(c, fields, "c_link", NULL);
    const char *kind = (const char *)field_text(c, fields, "kind", from("bin"))->bytes;
    if (!eq(kind, "bin") && !eq(kind, "lib")) syntax(c, "expected kind bin or lib");
    if (!root && !eq(kind, "lib")) syntax(c, "dependency must have kind lib");
    if (root && !eq(kind, "bin")) syntax(c, "expected an executable root package");
    Text *name = field_text(c, fields, "name", ion_path_basename(ion_path_parent(identity)));
    if (!name->header.len) syntax(c, "empty package name");
    p->name = (const char *)name->bytes;
    for (Package *other = p->next; other; other = other->next)
        if (other->name && eq(other->name, p->name)) syntax(c, format(c, "conflicting package: %s", p->name));
    Property *dependencies = property(fields, "dependencies");
    if (dependencies) {
        c->pos = dependencies->first;
        for (Property *d = json_object(c); d; d = d->next) {
            if (!letter((unsigned char)*d->name)) syntax(c, "invalid dependency alias");
            for (const char *id = d->name + 1; *id; ++id)
                if (!letter((unsigned char)*id) && !digit((unsigned char)*id)) syntax(c, "invalid dependency alias");
            c->pos = d->first;
            Property *spec = json_object(c);
            Text *relative = field_text(c, spec, "path", NULL);
            if (!relative || !relative->header.len || !spec || spec->next)
                syntax(c, "dependency requires a local path");
            Text *path = ion_path_join(ion_path_join(dir, relative), from("ion.json"));
            Dependency *dep = arena(c, sizeof *dep);
            dep->alias = d->name;
            dep->package = load_package(c, path, 0, depth + 1);
            dep->next = p->dependencies;
            p->dependencies = dep;
        }
    }
    Text *entry = field_text(c, fields, "entry", from(root ? "src/main.ion" : "src/lib.ion"));
    if (!entry->header.len) syntax(c, "empty manifest entry");
    p->entry = ion_path_join(dir, entry);
    load_module(c, p, p->entry, 0);
    p->active = 0;
    p->link_next = c->link_packages;
    c->link_packages = p;
    seek(c, save);
    return p;
}

static const char *head(Compiler *c, const char *path, const char **tail) {
    const char *dot = strchr(path, '.');
    *tail = dot ? dot + 1 : "";
    return dot ? spread(c, path, (size_t)(dot - path)) : path;
}

static void bind_modules(Compiler *c) {
    /* Loading a sibling in standalone mode may add modules ahead of the current list. */
    for (unsigned id = 1; id <= c->module_id; ++id) {
        Module *m = c->modules;
        while (m->id != id) m = m->next;
        Cursor save = cursor(c);
        seek(c, (Cursor){m->tokens, 0, m->count, (const char *)m->path->bytes});
        for (Binding *b = m->bindings; b; b = b->next) {
            if (b->kind != BIND_IMPORT && b->kind != BIND_SELECT_TYPE && b->kind != BIND_SELECT_FUNCTION)
                continue;
            c->pos = b->position;
            const char *tail;
            const char *id = head(c, b->path, &tail);
            if (eq(id,"std")) {
                if (b->kind == BIND_SELECT_TYPE) syntax(c,"std selective imports require function names with ()");
                continue;
            }
            Package *p = m->package;
            Module *found = NULL;
            for (Dependency *d = p->dependencies; d; d = d->next)
                if (eq(d->alias, id)) { found = d->package->root; break; }
            if (!found) {
                Binding *child = binding(p->root, id, BIND_EXPORT);
                if (child && child->public) found = child->module;
            }
            if (!found && !p->manifest) {
                Text *path = ion_path_join(ion_path_parent(p->root->path), ion_concat(from(id), from(".ion")));
                found = load_module(c, p, path, 0);
            }
            while (found && *tail) {
                id = head(c, tail, &tail);
                Binding *child = binding(found, id, BIND_EXPORT);
                found = child && child->public ? child->module : NULL;
            }
            if (!found) syntax(c, format(c, "unknown or private import: %s", b->path));
            b->module = found;
        }
        seek(c, save);
    }
}

static Nominal *resolve_type(Compiler *c, Module *m, const char *name, int external, unsigned depth) {
    if (depth > 256) syntax(c,"cyclic use declaration");
    const char *tail, *id = head(c,name,&tail);
    if (!*tail) {
        Nominal *t = named_type(m,id);
        if (t && (!external || t->public)) return t;
        Binding *b = binding(m,id,BIND_USE);
        if (b && (!external || b->public)) return resolve_type(c,m,b->path,0,depth+1);
        b = binding(m,id,BIND_SELECT_TYPE);
        if (b && (!external || b->public)) return resolve_type(c,b->module,b->name,1,depth+1);
    } else {
        Binding *b = binding(m,id,-1);
        if (b && b->module && (!external || (b->kind == BIND_EXPORT && b->public)))
            return resolve_type(c,b->module,tail,1,depth+1);
    }
    return NULL;
}

typedef struct { Function *functions; const char *name, *standard; int external; } Resolved;

static Resolved find_function(Compiler *c, Module *m, const char *name, int external, unsigned depth) {
    if (depth > 256) syntax(c, "cyclic use declaration");
    const char *tail, *id = head(c, name, &tail);
    if (!*tail) {
        for (Function *f = m->functions; f; f = f->next)
            if (eq(f->name,id) && (!external || f->public))
                return (Resolved){.functions = m->functions, .name = id, .external = external};
        Binding *b = binding(m, id, BIND_USE);
        if (b && (!external || b->public)) return find_function(c,m,b->path,0,depth+1);
        b = binding(m,id,BIND_SELECT_FUNCTION);
        if (b && (!external || b->public)) {
            if (b->module) return find_function(c,b->module,b->name,1,depth+1);
            return (Resolved){.standard = format(c,"%s.%s",b->path,b->name)};
        }
    } else {
        Binding *b = binding(m, id, -1);
        if (b && b->kind == BIND_IMPORT && !b->module && !external)
            return (Resolved){.standard = format(c, "%s.%s", b->path, tail)};
        if (b && b->module && (!external || (b->kind == BIND_EXPORT && b->public)))
            return find_function(c,b->module,tail,1,depth+1);
    }
    return (Resolved){.name = name};
}

static Resolved resolve(Compiler *c, Module *m, const char *name, int external, unsigned depth) {
    Resolved r = find_function(c,m,name,external,depth);
    if (!r.functions && !r.standard)
        syntax(c,format(c,"unknown or private function: %s",r.name));
    return r;
}

static void validate_selective_imports(Compiler *c, Module *m) {
    for (Binding *b = m->bindings; b; b = b->next) {
        if (b->kind == BIND_SELECT_TYPE && !resolve_type(c,b->module,b->name,1,0)) {
            c->pos = b->position;
            syntax(c,format(c,"unknown or private imported type: %s.%s",b->path,b->name));
        }
        if (b->kind == BIND_SELECT_FUNCTION && b->module) {
            Resolved r = find_function(c,b->module,b->name,1,0);
            if (!r.functions && !r.standard) {
                c->pos = b->position;
                syntax(c,format(c,"unknown or private imported function: %s.%s",b->path,b->name));
            }
        }
    }
}
