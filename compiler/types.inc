static int same_signature(Function *a, Function *b) {
    if (!eq(a->name,b->name) || a->count != b->count) return 0;
    for (size_t i = 0; i < a->count; ++i)
        if (!same(a->params[i].type,b->params[i].type)) return 0;
    return 1;
}

static void read_parameters(Compiler *c, Function *f) {
    Parameter params[128];
    need(c,"(");
    if (!take(c,")")) {
        do {
            if (f->count == sizeof params / sizeof *params) syntax(c,"too many function parameters");
            int moved = take(c,"move"), mutable = take(c,"mut");
            Type *type = parse_type(c,0,0);
            if (type->kind == TY_VOID) syntax(c,"parameter cannot have type void");
            const char *param = identifier(c);
            for (size_t i = 0; i < f->count; ++i)
                if (eq(params[i].name,param)) syntax(c,"duplicate parameter name");
            params[f->count++] = (Parameter){param,type,mutable,moved};
        } while (take(c,","));
        need(c,")");
    }
    if (f->count) {
        f->params = arena(c,f->count * sizeof *params);
        memcpy(f->params,params,f->count * sizeof *params);
    }
}

static Function *signature(Compiler *c, const char *name, Type *result, int foreign) {
    Function *f = arena(c,sizeof *f);
    *f = (Function){.module = c->module, .name = name, .type = result};
    read_parameters(c,f);
    if (!foreign) {
        f->body = c->pos;
        skip_body(c);
    }
    return f;
}

static int c_abi_type(Type *type) {
    /* shortcut: narrow integers and bool need target-specific ABI attributes, use a C wrapper. */
    return type->kind == TY_C_PTR || floating(type) || (integer(type) && bits(type) >= 32);
}

static void register_foreign(Compiler *c, Function *f) {
    const char *symbol = take(c,"as") ? identifier(c) : f->name;
    need(c,";");
    if (eq(symbol,"main") || !strncmp(symbol,"ion_",4))
        syntax(c,format(c,"reserved C symbol %s",symbol));
    if (f->type->kind != TY_VOID && !c_abi_type(f->type))
        syntax(c,"unsupported C return type");
    for (size_t i = 0; i < f->count; ++i) {
        Parameter *param = &f->params[i];
        if (!c_abi_type(param->type) || param->moved || param->mutable)
            syntax(c,"unsupported C parameter type or modifier");
    }
    f->foreign = 1;
    f->symbol = symbol;
    for (Function *other = c->foreign_functions; other; other = other->foreign_next) {
        if (!eq(other->symbol,symbol)) continue;
        if (!same(f->type,other->type) || f->count != other->count)
            syntax(c,format(c,"conflicting declarations for C symbol %s",symbol));
        for (size_t i = 0; i < f->count; ++i)
            if (!same(f->params[i].type,other->params[i].type))
                syntax(c,format(c,"conflicting declarations for C symbol %s",symbol));
        return;
    }
    f->foreign_next = c->foreign_functions;
    c->foreign_functions = f;
}

static void add_function(Compiler *c, Function **list, Function *f, const char *prefix) {
    unsigned overload = 0;
    for (; *list; list = &(*list)->next) {
        if (same_signature(*list,f)) syntax(c,format(c,"duplicate signature for %s",f->name));
        if (eq((*list)->name,f->name)) ++overload;
    }
    f->symbol = overload ? format(c,"%s.%u",prefix,overload) : prefix;
    *list = f;
}

static Member *member(Nominal *t, const char *name, Nominal **owner) {
    for (; t; t = t->base) {
        for (Member *m = t->members; m; m = m->next) {
            if (!eq(m->name,name)) continue;
            if (owner) *owner = t;
            return m;
        }
    }
    return NULL;
}

static void read_members(Compiler *c, Nominal *t) {
    int is_enum = t->type.kind == TY_ENUM;
    int64_t next_value = 0;
    Member **last = &t->members;
    while (!take(c,"}")) {
        if (take(c,";")) continue;
        Member *m = arena(c,sizeof *m);
        if (is_enum) {
            m->name = identifier(c);
            if (take(c,"=")) {
                int negative = take(c,"-");
                const char *raw = word(c);
                char *end;
                errno = 0;
                long long value = strtoll(raw,&end,10);
                if (!digit((unsigned char)*raw) || *end || errno == ERANGE)
                    syntax(c,"expected an integer enum value");
                next_value = negative ? -value : value;
                ++c->pos;
            }
            if (next_value < INT32_MIN || next_value > INT32_MAX) syntax(c,"enum value outside i32 range");
            m->value = next_value++;
            if (!take(c,",")) finish(c);
        } else {
            m->public = take(c,"public");
            int is_static = take(c,"static"), override = take(c,"override");
            int object = t->type.kind == TY_CLASS;
            int constructor = object && (at(c,"constructor") || at(c,t->name)) &&
                eq(c->tokens[c->pos+1].word,"(");
            if (constructor) {
                ++c->pos;
                m->name = "constructor";
                m->type = &types[TY_VOID];
            } else {
                m->type = parse_type(c,0,object);
                m->name = identifier(c);
            }
            if (at(c,"(")) {
                if (!object) syntax(c,"expected a struct field");
                if (constructor && (is_static || override)) syntax(c,"invalid constructor modifier");
                if (!is_static && eq(m->name,"super")) syntax(c,"reserved method name super");
                Function *f = signature(c,m->name,m->type,0);
                for (size_t i = 0; !is_static && i < f->count; ++i)
                    if (eq(f->params[i].name,"this") || eq(f->params[i].name,"super"))
                        syntax(c,"reserved parameter name");
                f->owner = t;
                f->constructor = constructor;
                f->is_static = is_static;
                f->override = override;
                f->public = m->public;
                add_function(c,constructor ? &t->constructors : &t->methods,f,
                    format(c,"ion.member.%u.%s.%s",t->module->id,t->name,
                        constructor ? "ctor" : format(c,"method.%s",f->name)));
                continue;
            }
            if (m->type->kind == TY_RESULT) syntax(c,"result<T> is only allowed as a return type");
            if (is_static || override || m->type->kind == TY_VOID)
                syntax(c,"invalid field declaration");
            finish(c);
        }
        for (Member *previous = t->members; previous; previous = previous->next)
            if (eq(previous->name,m->name)) syntax(c,format(c,"duplicate member %s",m->name));
        *last = m;
        last = &m->next;
    }
    if (is_enum && !t->members) syntax(c,"enum must declare at least one member");
    if (t->type.kind == TY_CLASS && !t->constructors) {
        Function *f = arena(c,sizeof *f);
        *f = (Function){.module = t->module, .owner = t, .name = "constructor",
            .symbol = format(c,"ion.member.%u.%s.ctor",t->module->id,t->name),
            .type = &types[TY_VOID], .constructor = 1};
        t->constructors = f;
    }
}

static void read_signatures(Compiler *c, Module *m) {
    c->module = m;
    seek(c,(Cursor){m->tokens,0,m->count,(const char *)m->path->bytes});
    while (*word(c)) {
        int public = take(c,"public");
        const char *op = word(c);
        if (eq(op,"import") || eq(op,"export") || eq(op,"use")) {
            read_binding(c,m,NULL,public);
        } else if (nominal_kind(op) >= 0) {
            ++c->pos;
            Nominal *t = named_type(m,identifier(c));
            if (take(c,":")) {
                Type *base = parse_type(c,0,0);
                if (t->type.kind != TY_CLASS || base->kind != TY_CLASS)
                    syntax(c,"only classes can inherit from a class");
                t->base = base->nominal;
            }
            need(c,"{");
            read_members(c,t);
        } else {
            int foreign = take(c,"extern");
            if (!foreign) take(c,"mut");
            Type *result = parse_type(c,0,1);
            const char *name = identifier(c);
            if (binding(m,name,-1) || named_type(m,name))
                syntax(c,format(c,"duplicate function %s",name));
            Function *f = signature(c,name,result,foreign);
            f->public = public;
            add_function(c,&m->functions,f,format(c,"ion.%u.%s",m->id,name));
            if (foreign) register_foreign(c,f);
        }
    }
}

static void layout_type(Compiler *c, Nominal *t, unsigned depth);

static void layout_field(Compiler *c, Type *t, unsigned depth) {
    if (t->kind == TY_STRUCT) layout_type(c,t->nominal,depth);
    else if (t->kind == TY_FIXED || t->kind == TY_RESULT) layout_field(c,t->element,depth);
}

static void layout_type(Compiler *c, Nominal *t, unsigned depth) {
    if (t->state == 2) return;
    if (depth > 128 || t->state == 1) syntax(c,format(c,"cyclic or too deeply nested layout for %s",t->name));
    t->state = 1;
    if (t->base) {
        layout_type(c,t->base,depth+1);
        t->fields = t->base->fields;
        t->virtuals = t->base->virtuals;
    } else if (t->type.kind == TY_CLASS) {
        t->fields = 4;
    }
    for (Member *m = t->members; m && t->type.kind != TY_ENUM; m = m->next) {
        if (t->base && member(t->base,m->name,NULL))
            syntax(c,format(c,"field %s already exists in a base class",m->name));
        m->index = t->fields++;
        layout_field(c,m->type,depth+1);
    }
    for (Function *f = t->methods; f; f = f->next) {
        Function *parent = NULL;
        for (Nominal *base = t->base; base && !parent; base = base->base)
            for (Function *inherited = base->methods; inherited; inherited = inherited->next)
                if (inherited->public && same_signature(inherited,f)) {
                    parent = inherited;
                    break;
                }
        if (parent) {
            if (!f->override || f->is_static || parent->is_static ||
                !f->public || !same(f->type,parent->type))
                syntax(c,format(c,"invalid override of %s",f->name));
            for (size_t i = 0; i < f->count; ++i)
                if (f->params[i].moved != parent->params[i].moved)
                    syntax(c,format(c,"override of %s changes move parameters",f->name));
            f->dispatch = parent->dispatch;
        } else if (f->override) syntax(c,format(c,"no base method to override: %s",f->name));
        else if (!f->is_static && f->public) f->dispatch = ++t->virtuals;
    }
    t->state = 2;
}

static void prepare_types(Compiler *c) {
    for (Module *m = c->modules; m; m = m->next) read_signatures(c,m);
    for (Module *m = c->modules; m; m = m->next) {
        seek(c,(Cursor){m->tokens,0,m->count,(const char *)m->path->bytes});
        validate_selective_imports(c,m);
        for (Nominal *t = m->types; t; t = t->next) {
            seek(c,(Cursor){m->tokens,t->start,m->count,(const char *)m->path->bytes});
            layout_type(c,t,0);
        }
    }
}
