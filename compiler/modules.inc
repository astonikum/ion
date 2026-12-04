enum { BIND_IMPORT, BIND_EXPORT, BIND_USE };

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

static Binding *binding(Module *m, const char *id, int kind) {
    for (Binding *b = m->bindings; b; b = b->next)
        if ((kind < 0 || b->kind == kind) && eq(b->name, id)) return b;
    return NULL;
}

static Function *function(Module *m, const char *name) {
    for (Function *f = m->functions; f; f = f->next) if (eq(f->name, name)) return f;
    return NULL;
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
    Function **last_function = &m->functions;
    while (*word(c)) {
        int public = take(c, "public");
        const char *op = word(c);
        if (eq(op, "export") || eq(op, "import") || eq(op, "use")) {
            ++c->pos;
            int kind = eq(op, "export") ? BIND_EXPORT : eq(op, "import") ? BIND_IMPORT : BIND_USE;
            const char *target = kind == BIND_EXPORT ? identifier(c) : qualified(c);
            const char *name = kind != BIND_EXPORT && take(c, "as") ? identifier(c) : binding_name(target);
            if (binding(m, name, -1) || function(m, name)) syntax(c, format(c, "duplicate binding %s", name));
            Binding *b = arena(c, sizeof *b);
            *b = (Binding){.name = name, .path = target, .kind = kind, .public = public};
            *last_binding = b;
            last_binding = &b->next;
            finish(c);
            continue;
        }
        take(c, "mut");
        Type *result = parse_type(c, 0);
        const char *name = identifier(c);
        if (binding(m, name, -1) || function(m, name)) syntax(c, format(c, "duplicate function %s", name));
        Function *f = arena(c, sizeof *f);
        *f = (Function){.module = m, .name = name, .symbol = format(c, "ion.%u.%s", m->id, name),
                        .type = result, .public = public};
        *last_function = f;
        last_function = &f->next;
        need(c, "(");
        Parameter params[128];
        if (!take(c, ")")) {
            do {
                if (f->count == sizeof params / sizeof *params) syntax(c, "too many function parameters");
                int moved = take(c, "move"), mutable = take(c, "mut");
                Type *t = parse_type(c, 0);
                if (t->kind == TY_VOID) syntax(c, "parameter cannot have type void");
                const char *param = identifier(c);
                for (size_t i = 0; i < f->count; ++i)
                    if (eq(params[i].name, param)) syntax(c, "duplicate parameter name");
                params[f->count++] = (Parameter){param, t, mutable, moved};
            } while (take(c, ","));
            need(c, ")");
        }
        if (f->count) {
            f->params = arena(c, f->count * sizeof *params);
            memcpy(f->params, params, f->count * sizeof *params);
        }
        f->body = c->pos;
        need(c, "{");
        unsigned braces = 1;
        while (braces) {
            if (!*word(c)) syntax(c, "unterminated function");
            if (at(c, "{")) ++braces;
            if (at(c, "}")) --braces;
            ++c->pos;
        }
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
            if (b->kind != BIND_IMPORT) continue;
            const char *tail;
            const char *id = head(c, b->path, &tail);
            if (eq(id, "std")) continue;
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

typedef struct { Function *fn; const char *standard; } Resolved;

static Resolved resolve(Compiler *c, Module *m, const char *name, int external, unsigned depth) {
    if (depth > 256) syntax(c, "cyclic use declaration");
    const char *tail, *id = head(c, name, &tail);
    if (!*tail) {
        Function *f = function(m, id);
        if (f && (!external || f->public)) return (Resolved){f, NULL};
        Binding *b = binding(m, id, BIND_USE);
        if (b && (!external || b->public)) return resolve(c, m, b->path, 0, depth + 1);
    } else {
        Binding *b = binding(m, id, -1);
        if (b && b->kind == BIND_IMPORT && !b->module && !external)
            return (Resolved){NULL, format(c, "%s.%s", b->path, tail)};
        if (b && b->module && (!external || (b->kind == BIND_EXPORT && b->public)))
            return resolve(c, b->module, tail, 1, depth + 1);
    }
    syntax(c, format(c, "unknown or private function: %s", name));
}
