static void emit(Compiler *c, const char *line) {
    append_ir(c, &c->body, "  ");
    append_ir(c, &c->body, line);
    append_ir(c, &c->body, "\n");
}

static const char *fresh(Compiler *c, const char *prefix) { return format(c, "%s%u", prefix, ++c->serial); }

static const char *reg(Compiler *c, const char *op) {
    const char *r = fresh(c, "%v");
    emit(c, format(c, "%s = %s", r, op));
    return r;
}

static const char *slot(Compiler *c, Type *type, int zero) {
    const char *r = fresh(c, "%s"), *t = llvm_type(c, type);
    append_ir(c, &c->slots, format(c, "  %s = alloca %s\n", r, t));
    if (zero) append_ir(c, &c->slots, format(c, "  store %s zeroinitializer, ptr %s\n", t, r));
    return r;
}

static void branch(Compiler *c, const char *label) {
    if (!c->terminated) emit(c, format(c, "br label %%%s", label));
    c->terminated = 1;
}

static void conditional_branch(Compiler *c, const char *pred, const char *a, const char *b) {
    emit(c, format(c, "br i1 %s, label %%%s, label %%%s", pred, a, b));
    c->terminated = 1;
}

static void label(Compiler *c, const char *name) {
    if (!c->terminated) branch(c, name);
    append_ir(c, &c->body, format(c, "%s:\n", name));
    c->terminated = 0;
}

static void ensure_block(Compiler *c) {
    if (c->terminated) label(c, fresh(c, "dead"));
}

static void guard(Compiler *c, const char *bad) {
    const char *fail = fresh(c, "invalid"), *ok = fresh(c, "valid");
    conditional_branch(c, bad, fail, ok);
    label(c, fail);
    emit(c, "call void @llvm.trap()");
    emit(c, "unreachable");
    c->terminated = 1;
    label(c, ok);
}

static int has_refs(Type *t) {
    if (t->kind == TY_STRING || collection_type(t) || t->kind == TY_CLASS || t->kind == TY_TASK || t->kind == TY_FN ||
        t->kind == TY_ERROR_VALUE || t->kind == TY_RESULT) return 1;
    if (t->kind == TY_FIXED) return t->count && has_refs(t->element);
    if (t->kind == TY_STRUCT)
        for (Member *m = t->nominal->members; m; m = m->next) if (has_refs(m->type)) return 1;
    return 0;
}

static const char *field_address(Compiler *c, const char *layout, const char *base, unsigned index) {
    return reg(c,format(c,"getelementptr %s, ptr %s, i32 0, i32 %u",layout,base,index));
}

static void refs(Compiler *c, Type *t, const char *address, unsigned mode) {
    if (!has_refs(t)) return;
    if (t->kind == TY_STRUCT) {
        for (Member *m = t->nominal->members; m; m = m->next)
            if (has_refs(m->type)) refs(c,m->type,field_address(c,t->nominal->layout,address,m->index),mode);
        return;
    }
    if (t->kind == TY_FIXED && t->element->kind == TY_STRUCT) {
        const char *counter = slot(c,&types[TY_U64],0);
        const char *loop = fresh(c,"refs_loop"), *end = fresh(c,"refs_end");
        emit(c,format(c,"store i64 0, ptr %s",counter));
        label(c,loop);
        const char *index = reg(c,format(c,"load i64, ptr %s",counter));
        const char *element = reg(c,format(c,"getelementptr %s, ptr %s, i64 0, i64 %s",
            llvm_type(c,t),address,index));
        refs(c,t->element,element,mode);
        const char *next = reg(c,format(c,"add i64 %s, 1",index));
        emit(c,format(c,"store i64 %s, ptr %s",next,counter));
        conditional_branch(c,reg(c,format(c,"icmp ult i64 %s, %" PRIu64,next,t->count)),loop,end);
        label(c,end);
        return;
    }
    uint64_t count = 1;
    if (t->kind == TY_FIXED) { count = t->count; t = t->element; }
    unsigned fields = t->kind == TY_RESULT || t->kind == TY_ERROR_VALUE ? 2 : 1;
    emit(c, format(c, "call void @ion_refs(ptr %s, i64 %" PRIu64
        ", i64 ptrtoint (ptr getelementptr (%s, ptr null, i64 1) to i64), i64 %u, i32 %u)",
        address,count,llvm_type(c,t),fields,mode));
    if (t->kind == TY_RESULT && has_refs(t->element))
        refs(c,t->element,field_address(c,llvm_type(c,t),address,2),mode);
}

static void store(Compiler *c, Operand v, const char *address, int retain_refs) {
    const char *t = llvm_type(c, v.type);
    if (retain_refs && has_refs(v.type)) {
        const char *temporary = slot(c, v.type, 0);
        emit(c, format(c, "store %s %s, ptr %s", t, v.ir, temporary));
        refs(c, v.type, temporary, 1);
        refs(c, v.type, address, 2);
    }
    emit(c, format(c, "store %s %s, ptr %s", t, v.ir, address));
}

static Local *find_local(Local *locals, const char *name) {
    for (Local *v = locals; v; v = v->next) if (eq(v->name, name)) return v;
    return NULL;
}

static Local *declare_local(Compiler *c, const char *name, Type *type, int mutable) {
    for (Local *v = c->locals; v && v->depth == c->depth; v = v->next)
        if (eq(v->name, name)) syntax(c, format(c, "duplicate variable %s", name));
    Local *v = arena(c, sizeof *v);
    *v = (Local){.next = c->locals, .allocated = c->allocated, .name = name,
        .slot = slot(c,type,1), .init_slot = slot(c,&types[TY_BOOL],1),
        .type = type, .depth = c->depth, .mutable = mutable};
    c->locals = c->allocated = v;
    return v;
}

static int task_value(Type *t) {
    if (t->kind == TY_CLASS || t->kind == TY_FN || collection_type(t)) return 0;
    if (t->kind == TY_FIXED || t->kind == TY_RESULT)
        return task_value(t->element);
    if (t->kind == TY_STRUCT)
        for (Member *m = t->nominal->members; m; m = m->next)
            if (!task_value(m->type)) return 0;
    return 1;
}

static Local *outer_local(CaptureScope *scope, const char *name) {
    for (; scope; scope = scope->parent) {
        Local *v = find_local(scope->outer,name);
        if (v) return v;
    }
    return NULL;
}

static Local *local(Compiler *c, const char *name) {
    Local *v = find_local(c->locals,name);
    if (v || !c->capture) return v;
    CaptureScope *scope = c->capture;
    for (Capture *item = scope->first; item; item = item->next)
        if (eq(item->local->name,name)) return item->local;
    v = outer_local(scope,name);
    if (!v) return NULL;
    if (!scope->closure && !task_value(v->type))
        syntax(c,format(c,"cannot capture shared mutable value %s in async",name));

    Local *copy;
    if (scope->closure) {
        copy = arena(c,sizeof *copy);
        *copy = (Local){.name = name, .type = v->type, .mutable = v->mutable,
            .init_slot = slot(c,&types[TY_BOOL],0)};
    } else {
        Local *locals = c->locals;
        unsigned depth = c->depth;
        c->locals = NULL;
        c->depth = 0;
        copy = declare_local(c,name,v->type,0);
        c->locals = locals;
        c->depth = depth;
    }
    copy->initialized = 1;

    Capture *item = arena(c,sizeof *item);
    *item = (Capture){.local = copy, .index = scope->count++ + (scope->closure ? 4 : 0)};
    *scope->last = item;
    scope->last = &item->next;

    Ir body = c->body;
    c->body = scope->setup;
    const char *source = field_address(c,scope->layout,"%captures",item->index);
    if (scope->closure) copy->slot = source;
    else {
        const char *type = llvm_type(c,v->type);
        const char *value = reg(c,format(c,"load %s, ptr %s",type,source));
        emit(c,format(c,"store %s %s, ptr %s",type,value,copy->slot));
    }
    emit(c,format(c,"store i32 1, ptr %s",copy->init_slot));
    scope->setup = c->body;
    c->body = body;
    return copy;
}

static Operand immediate(Type *type, const char *ir) { return (Operand){.type = type, .ir = ir}; }

static Operand load(Compiler *c, Type *type, const char *address) {
    Operand v = immediate(type, reg(c, format(c, "load %s, ptr %s", llvm_type(c,type), address)));
    v.address = address;
    return v;
}

static void initialized(Compiler *c, Local *v, int value) {
    v->initialized = value;
    store(c,immediate(&types[TY_BOOL],value ? "1" : "0"),v->init_slot,0);
}

static void require_initialized(Compiler *c, Local *v) {
    if (!v->initialized) syntax(c,format(c,"uninitialized variable: %s",v->name));
    const char *flag = load(c,&types[TY_BOOL],v->init_slot).ir;
    guard(c,reg(c,format(c,"icmp eq i32 %s, 0",flag)));
}

typedef struct State {
    struct State *next;
    Local *local;
    int initialized;
} State;

static State *snapshot(Compiler *c) {
    State *state = NULL;
    for (Local *v = c->locals; v; v = v->next) {
        State *s = arena(c,sizeof *s);
        *s = (State){state,v,v->initialized};
        state = s;
    }
    return state;
}

static void restore(State *state) {
    for (; state; state = state->next) state->local->initialized = state->initialized;
}

static void merge_state(State *state) {
    for (; state; state = state->next)
        if (state->local->initialized != state->initialized) state->local->initialized = -1;
}

static Operand string_value(Compiler *c, Text *text) {
    const char *g = format(c, "@.text.%u", ++c->global_id);
    size_t n = text->header.len;
    if (n > (SIZE_MAX - 1) / 3) abort();
    char *bytes = arena(c, 3 * n + 1);
    static const char hex[] = "0123456789ABCDEF";
    for (size_t i = 0; i < n; ++i) {
        bytes[3*i] = '\\';
        bytes[3*i+1] = hex[text->bytes[i] >> 4];
        bytes[3*i+2] = hex[text->bytes[i] & 15];
    }
    append_ir(c,&c->globals,format(c, "%s = private constant {i64, i64, [%zu x i8]} "
        "{i64 0, i64 %zu, [%zu x i8] c\"%s\\00\"}\n", g,n+1,n,n+1,bytes));
    return immediate(&types[TY_STRING], g);
}

static const char *number_prefix(const char *s) {
    if (*s == '-') ++s;
    while (digit((unsigned char)*s)) ++s;
    if (*s == '.' && digit((unsigned char)s[1])) {
        ++s;
        while (digit((unsigned char)*s)) ++s;
    }
    if (*s == 'e' || *s == 'E') {
        const char *exponent = s + 1;
        if (*exponent == '-' || *exponent == '+') ++exponent;
        if (digit((unsigned char)*exponent)) {
            s = exponent + 1;
            while (digit((unsigned char)*s)) ++s;
        }
    }
    return s;
}

static const char *number_ir(Compiler *c, const char *s, Type *t) {
    char *end;
    errno = 0;
    if (floating(t)) {
        double n = strtod(s, &end);
        if (t->kind == TY_F32) n = (float)n;
        if (*end || !isfinite(n)) syntax(c, format(c, "literal outside %s range", type_names[t->kind]));
        uint64_t encoded;
        memcpy(&encoded, &n, sizeof encoded);
        return format(c, "0x%016" PRIX64, encoded);
    }
    int negative = *s == '-';
    uint64_t n = strtoull(s + negative, &end, 10);
    int width = bits(t);
    uint64_t bound = unsigned_type(t) ? (UINT64_MAX >> (64 - width)) :
        (UINT64_C(1) << (width - 1)) - (negative ? 0 : 1);
    if (*end) syntax(c, "integer suffix on floating-point literal");
    if (errno == ERANGE || n > bound || (negative && unsigned_type(t) && n))
        syntax(c, format(c, "literal outside %s range", type_names[t->kind]));
    return format(c, "%s%" PRIu64, negative && n ? "-" : "", n);
}

static Operand numeric(Compiler *c, const char *token, int negative) {
    const char *suffix = number_prefix(token);
    const char *value = spread(c, token, (size_t)(suffix - token));
    if (negative) value = format(c, "-%s", value);
    Type *type = &types[TY_I32];
    if (*suffix) {
        int kind = scalar_kind(suffix);
        if (kind < TY_I8 || kind > TY_F64) syntax(c, format(c,"unsupported numeric suffix: %s", suffix));
        type = &types[kind];
    } else if (strpbrk(value, ".eE")) type = &types[TY_F64];
    else if (negative) {
        if (strtoull(value + 1,NULL,10) > UINT64_C(2147483648)) type = &types[TY_I64];
    } else {
        uint64_t n = strtoull(value,NULL,10);
        if (n > INT32_MAX) type = &types[n > INT64_MAX ? TY_U64 : TY_I64];
    }
    Operand v = immediate(type, number_ir(c,value,type));
    if (!*suffix) v.literal = value;
    return v;
}

static const char *extract(Compiler *c, Operand v, unsigned at) {
    return reg(c, format(c,"extractvalue %s %s, %u",llvm_type(c,v.type),v.ir,at));
}

static Operand insert(Compiler *c, Operand aggregate, Operand value, uint64_t at) {
    return immediate(aggregate.type, reg(c,format(c,"insertvalue %s %s, %s %s, %" PRIu64,
        llvm_type(c,aggregate.type),aggregate.ir,llvm_type(c,value.type),value.ir,at)));
}

static Operand cast(Compiler *c, Operand v, Type *to) {
    if (same(v.type,to)) return v;
    const char *op = NULL;
    if ((integer(v.type) || v.type->kind == TY_BOOL) && (integer(to) || to->kind == TY_BOOL)) {
        if (bits(v.type) == bits(to)) return immediate(to,v.ir);
        op = bits(v.type) > bits(to) ? "trunc" :
            (unsigned_type(v.type) || v.type->kind == TY_BOOL ? "zext" : "sext");
    } else if (floating(v.type) && floating(to)) op = to->kind == TY_F64 ? "fpext" : "fptrunc";
    else if (integer(v.type) && floating(to)) op = unsigned_type(v.type) ? "uitofp" : "sitofp";
    else if (floating(v.type) && integer(to)) {
        int is_unsigned = unsigned_type(to);
        double upper = (double)(UINT64_C(1) << (bits(to) - 1));
        upper *= is_unsigned ? 2 : 1;
        double lower = is_unsigned ? -1.0 : -upper;
        // A fraction just below the signed minimum can still truncate to it.
        int inclusive = !is_unsigned && bits(to) == 64;
        if (!is_unsigned && !inclusive) lower -= 1.0;
        const char *value = v.type->kind == TY_F32 ? reg(c,format(c,"fpext float %s to double",v.ir)) : v.ir;
        const char *below = reg(c,format(c,"fcmp %s double %s, %.1f",inclusive ? "olt" : "ole",value,lower));
        const char *above = reg(c,format(c,"fcmp uge double %s, %.1f",value,upper));
        guard(c,reg(c,format(c,"or i1 %s, %s",below,above)));
        op = is_unsigned ? "fptoui" : "fptosi";
    }
    if (!op) syntax(c, "invalid numeric conversion");
    return immediate(to,reg(c,format(c,"%s %s %s to %s",op,llvm_type(c,v.type),v.ir,llvm_type(c,to))));
}

static Operand convert(Compiler *c, Operand v, Type *to) {
    if (same(v.type,to)) return v;
    if (v.type->kind == TY_CLASS && to->kind == TY_CLASS &&
        inheritance_distance(v.type->nominal,to->nominal) >= 0) return immediate(to,v.ir);
    if (v.type->kind == TY_ERROR_VALUE && to->kind == TY_RESULT) {
        Operand r = immediate(to,"zeroinitializer");
        r = insert(c,r,immediate(&types[TY_STRING],extract(c,v,0)),0);
        return insert(c,r,immediate(&types[TY_STRING],extract(c,v,1)),1);
    }
    if (v.literal && (integer(v.type) || floating(v.type)) && (integer(to) || floating(to))) return immediate(to,number_ir(c,v.literal,to));
    if (v.literal && to->kind == TY_RESULT && v.type->kind == TY_RESULT &&
        (integer(to->element) || floating(to->element))) {
        return insert(c,immediate(to,"zeroinitializer"),
                      immediate(to->element,number_ir(c,v.literal,to->element)),2);
    }
    syntax(c,format(c,"expected %s, found %s",type_name(to),type_name(v.type)));
}

static const char *predicate(Compiler *c, Operand v) {
    const char *t = llvm_type(c,v.type);
    if (floating(v.type)) return reg(c,format(c,"fcmp une %s %s, 0.0",t,v.ir));
    if (integer(v.type) || v.type->kind == TY_BOOL) return reg(c,format(c,"icmp ne %s %s, 0",t,v.ir));
    syntax(c,"expected a scalar condition");
}

static Operand bool_value(Compiler *c, const char *i1) {
    return immediate(&types[TY_BOOL],reg(c,format(c,"zext i1 %s to i32",i1)));
}

static void return_value(Compiler *c, Operand v) {
    if (c->fn->type->kind != TY_VOID) store(c,convert(c,v,c->fn->type),"%return",1);
    branch(c,"exit");
}

static Operand try_value(Compiler *c, Operand v) {
    if (!c->fn->type) syntax(c,"try in a lambda requires an explicit result return type");
    if (v.type->kind != TY_RESULT || c->fn->type->kind != TY_RESULT)
        syntax(c,"try requires a result value and a result-returning function");
    const char *code = extract(c,v,0);
    const char *fail = fresh(c,"error"), *ok = fresh(c,"success");
    conditional_branch(c,reg(c,format(c,"icmp ne ptr %s, null",code)),fail,ok);
    label(c,fail);
    Operand err = immediate(&types[TY_ERROR_VALUE],"zeroinitializer");
    err = insert(c,err,immediate(&types[TY_STRING],code),0);
    err = insert(c,err,immediate(&types[TY_STRING],extract(c,v,1)),1);
    return_value(c,err);
    label(c,ok);
    if (v.type->element->kind == TY_VOID) return immediate(&types[TY_VOID],"");
    return immediate(v.type->element,extract(c,v,2));
}

static const char *runtime_declarations =
    "declare ptr @ion_mark()\n"
    "declare void @ion_reset(ptr)\n"
    "declare void @ion_refs(ptr, i64, i64, i64, i32)\n"
    "declare i32 @ion_compare(ptr, ptr)\n"
    "declare ptr @ion_concat(ptr, ptr)\n"
    "declare void @ion_init_args(i32, ptr)\n"
    "declare ptr @ion_task_new(i64, i64, ptr, ptr)\n"
    "declare ptr @ion_task_captures(ptr)\n"
    "declare void @ion_task_start(ptr)\n"
    "declare ptr @ion_task_await(ptr)\n"
    "declare void @ion_task_drain()\n"
    "declare void @llvm.trap()\n"
    "declare void @ion_print_text(ptr)\n"
    "declare void @ion_print_bool(i32)\n"
    "declare void @ion_print_i(i64)\n"
    "declare void @ion_print_u(i64)\n"
    "declare void @ion_print_f(double, i32)\n"
    "declare void @ion_newline()\n"
    "declare ptr @ion_collection_new(i32, i32)\n"
    "declare i64 @ion_collection_len(ptr)\n"
    "declare void @ion_collection_clear(ptr)\n"
    "declare void @ion_collection_push(ptr, i64, i32)\n"
    "declare void @ion_collection_get(ptr, ptr, i64)\n"
    "declare void @ion_collection_set(ptr, ptr, i64, i64)\n"
    "declare void @ion_collection_insert(ptr, ptr, i64, i64)\n"
    "declare void @ion_collection_remove(ptr, ptr, i64)\n"
    "declare void @ion_collection_pop(ptr, ptr, i32)\n"
    "declare void @ion_collection_peek(ptr, ptr, i32)\n"
    "declare ptr @ion_array_join(ptr, ptr)\n"
    "declare void @ion_map_get(ptr, ptr, i64)\n"
    "declare void @ion_map_set(ptr, i64, i64)\n"
    "declare i32 @ion_map_has(ptr, i64)\n"
    "declare i32 @ion_map_remove(ptr, i64)\n";
