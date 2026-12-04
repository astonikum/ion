static int accessible(Compiler *c, Nominal *owner, int public) {
    return public || c->fn->owner == owner;
}

static const char *object_drop(Compiler *c, Nominal *t) {
    return format(c,"ion.drop.%u.%s",t->module->id,t->name);
}

static void append_fields(Compiler *c, Nominal *t) {
    if (t->base) append_fields(c,t->base);
    for (Member *m = t->members; m; m = m->next)
        append_ir(c,&c->output,format(c,"%s%s",m->index ? ", " : "",llvm_type(c,m->type)));
}

static void emit_type(Compiler *c, Nominal *t) {
    if (t->type.kind == TY_ENUM) return;
    int object = t->type.kind == TY_CLASS;
    append_ir(c,&c->output,format(c,"%s = type {%s",t->layout,object ? "i64, i64, ptr, ptr" : ""));
    append_fields(c,t);
    append_ir(c,&c->output,"}\n");
}

static void emit_class_support(Compiler *c, Nominal *t) {
    if (t->type.kind != TY_CLASS) return;
    if (t->virtuals) {
        Function **table = arena(c,t->virtuals * sizeof *table);
        for (Nominal *base = t; base; base = base->base)
            for (Function *f = base->methods; f; f = f->next)
                if (f->dispatch && !table[f->dispatch-1]) table[f->dispatch-1] = f;
        append_ir(c,&c->output,format(c,"%s = private constant [%u x ptr] [",t->vtable,t->virtuals));
        for (unsigned i = 0; i < t->virtuals; ++i)
            append_ir(c,&c->output,format(c,"%sptr @%s",i ? ", " : "",table[i]->symbol));
        append_ir(c,&c->output,"]\n");
    }
    c->body = (Ir){0};
    c->slots = (Ir){0};
    c->serial = 0;
    c->terminated = 0;
    for (Nominal *base = t; base; base = base->base)
        for (Member *m = base->members; m; m = m->next)
            if (has_refs(m->type)) refs(c,m->type,field_address(c,t->layout,"%self",m->index),2);
    emit(c,"ret void");
    append_ir(c,&c->output,format(c,"define internal void @%s(ptr %%self) {\nentry:\n%s%s}\n\n",
        object_drop(c,t),contents(&c->slots),contents(&c->body)));
}

static Operand new_object(Compiler *c, Nominal *t) {
    declare_ir(c,"ptr","ion_object_new","i64, ptr");
    const char *ptr = reg(c,format(c,"call ptr @ion_object_new(i64 ptrtoint (ptr getelementptr "
        "(%s, ptr null, i64 1) to i64), ptr @%s)",t->layout,object_drop(c,t)));
    if (t->virtuals) emit(c,format(c,"store ptr %s, ptr %s",t->vtable,field_address(c,t->layout,ptr,3)));
    return immediate(&t->type,ptr);
}

static int literal_fits(const char *s, Type *to) {
    char *end;
    if (floating(to)) {
        double n = strtod(s,&end);
        return !*end && (to->kind == TY_F32 ? isfinite((float)n) : isfinite(n));
    }
    if (!integer(to)) return 0;
    int negative = *s == '-';
    errno = 0;
    uint64_t n = strtoull(s+negative,&end,10);
    int width = bits(to);
    uint64_t bound = unsigned_type(to) ? (UINT64_MAX >> (64-width)) :
        (UINT64_C(1) << (width-1)) - (negative ? 0 : 1);
    return !*end && errno != ERANGE && n <= bound && (!negative || !unsigned_type(to) || !n);
}

static int conversion_rank(Operand from, Type *to) {
    if (same(from.type,to)) return 0;
    if (from.type->kind == TY_CLASS && to->kind == TY_CLASS)
        return inheritance_distance(from.type->nominal,to->nominal);
    if (to->kind == TY_RESULT && from.type->kind == TY_ERROR_VALUE) return 1;
    if (from.type->kind == TY_RESULT) {
        if (to->kind != TY_RESULT) return -1;
        to = to->element;
    }
    return from.literal && literal_fits(from.literal,to) ? 1 : -1;
}

typedef struct Candidate {
    struct Candidate *next;
    Function *fn;
    int ranks[];
} Candidate;

static int better(Candidate *a, Candidate *b) {
    int strict = 0;
    for (size_t i = 0; i < a->fn->count; ++i) {
        if (a->ranks[i] > b->ranks[i]) return 0;
        if (a->ranks[i] < b->ranks[i]) strict = 1;
    }
    return strict;
}

static void consider(Compiler *c, Candidate **list, Function *f, Operand *args, size_t count) {
    if (f->count != count) return;
    int ranks[128];
    for (size_t i = 0; i < count; ++i) {
        if (f->params[i].moved && !args[i].moved) return;
        ranks[i] = conversion_rank(args[i],f->params[i].type);
        if (ranks[i] < 0) return;
    }
    Candidate *candidate = arena(c,sizeof *candidate + count * sizeof *ranks);
    candidate->fn = f;
    memcpy(candidate->ranks,ranks,count * sizeof *ranks);
    candidate->next = *list;
    *list = candidate;
}

static Function *select_overload(Compiler *c, const char *name, Candidate *list) {
    if (!list) syntax(c,format(c,"no matching overload for %s",name));
    Candidate *best = list;
    for (Candidate *p = list->next; p; p = p->next) if (better(p,best)) best = p;
    for (Candidate *p = list; p; p = p->next)
        if (p != best && !better(best,p)) syntax(c,format(c,"ambiguous overload for %s",name));
    return best->fn;
}

static Operand invoke_function(Compiler *c, Function *f, Operand *args, size_t count, Operand receiver, int direct) {
    for (size_t i = 0; i < count; ++i) args[i] = convert(c,args[i],f->params[i].type);
    const char *target = f->symbol;
    if (receiver.type) {
        if (!direct && f->dispatch) {
            const char *table = load(c,&types[TY_STRING],
                field_address(c,f->owner->layout,receiver.ir,3)).ir;
            const char *entry = reg(c,format(c,"getelementptr ptr, ptr %s, i32 %u",table,f->dispatch-1));
            target = load(c,&types[TY_STRING],entry).ir;
        }
        memmove(args+1,args,count * sizeof *args);
        args[0] = receiver;
        ++count;
    }
    return invoke(c,f->type,target,args,count);
}

static Function *constructor_for(Compiler *c, Nominal *t, Operand *args, size_t count) {
    Candidate *list = NULL;
    for (Function *f = t->constructors; f; f = f->next)
        if (accessible(c,t,f->public)) consider(c,&list,f,args,count);
    return select_overload(c,format(c,"%s constructor",t->name),list);
}

static Function *method_for(Compiler *c, Nominal *t, const char *name, Operand *args, size_t count, int is_static) {
    Candidate *list = NULL;
    for (Nominal *owner = t; owner; owner = owner->base) {
        for (Function *f = owner->methods; f; f = f->next) {
            if (f->is_static != is_static || !eq(f->name,name) || !accessible(c,owner,f->public)) continue;
            Candidate *p = list;
            while (p && !same_signature(p->fn,f)) p = p->next;
            if (!p) consider(c,&list,f,args,count);
        }
    }
    return select_overload(c,name,list);
}

static void guard_null(Compiler *c, Operand value) {
    guard(c,reg(c,format(c,"icmp eq ptr %s, null",value.ir)));
}
