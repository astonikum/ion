static const char *task_size(Compiler *c, const char *layout) {
    return format(c,"ptrtoint (ptr getelementptr (%s, ptr null, i64 1) to i64)",layout);
}

static Operand async_value(Compiler *c) {
    Type *type = &types[TY_VOID];
    int typed = take(c,"<");
    if (typed) {
        type = parse_type(c,0,1);
        need(c,">");
    }
    int is_block = at(c,"{");
    if (!is_block && (typed || !letter((unsigned char)*word(c))))
        syntax(c,"expected a call or block after async");

    Function *outer_fn = c->fn;
    Local *outer_locals = c->locals, *outer_allocated = c->allocated;
    Control *outer_control = c->control;
    Ir outer_body = c->body, outer_slots = c->slots;
    unsigned outer_depth = c->depth, outer_serial = c->serial;
    int outer_terminated = c->terminated;
    const char *symbol = format(c,"ion.async.%u",++c->global_id);
    CaptureScope scope = {.parent = c->capture, .outer = outer_locals,
        .layout = format(c,"%%%s.captures",symbol)};
    scope.last = &scope.first;
    Function worker = {.name = "async block", .type = type, .owner = outer_fn->owner, .is_static = 1};
    c->capture = &scope;
    c->fn = &worker;
    c->locals = c->allocated = NULL;
    c->control = NULL;
    c->body = c->slots = (Ir){0};
    c->depth = c->serial = c->terminated = 0;

    if (is_block) {
        if (type->kind != TY_VOID)
            append_ir(c,&c->slots,format(c,"  %%return = alloca %s\n",llvm_type(c,type)));
        if (has_refs(type))
            append_ir(c,&c->slots,format(c,"  store %s zeroinitializer, ptr %%return\n",llvm_type(c,type)));
        block(c);
        if (!c->terminated && type->kind != TY_VOID)
            syntax(c,"async block may exit without returning a value");
    } else {
        Operand value = atom(c);
        if (!value.called) syntax(c,"async expects a call");
        worker.type = type = value.type;
        if (type->kind != TY_VOID) {
            append_ir(c,&c->slots,format(c,"  %%return = alloca %s\n",llvm_type(c,type)));
            store(c,value,"%return",0);
            refs(c,type,"%return",1);
        }
    }
    if (!task_value(type) || type->kind == TY_ERROR_VALUE)
        syntax(c,"async result must be a value that can cross threads");
    label(c,"exit");
    for (Local *v = c->allocated; v; v = v->allocated) refs(c,v->type,v->slot,2);
    if (type->kind != TY_VOID) store(c,load(c,type,"%return"),"%result",0);
    emit(c,"ret void");

    append_ir(c,&c->workers,format(c,"define internal void @%s(ptr %%captures, ptr %%result) {\n"
        "entry:\n  %%mark = call ptr @ion_mark()\n",symbol));
    append_ir(c,&c->workers,contents(&c->slots));
    append_ir(c,&c->workers,contents(&scope.setup));
    append_ir(c,&c->workers,contents(&c->body));
    append_ir(c,&c->workers,"}\n\n");

    const char *drop = "null";
    if (has_refs(type)) {
        drop = format(c,"@%s.drop",symbol);
        c->slots = c->body = (Ir){0};
        refs(c,type,"%result",2);
        emit(c,"ret void");
        append_ir(c,&c->workers,format(c,"define internal void %s(ptr %%result) {\nentry:\n",drop));
        append_ir(c,&c->workers,contents(&c->slots));
        append_ir(c,&c->workers,contents(&c->body));
        append_ir(c,&c->workers,"}\n\n");
    }

    c->capture = scope.parent;
    c->fn = outer_fn;
    c->locals = outer_locals;
    c->allocated = outer_allocated;
    c->control = outer_control;
    c->body = outer_body;
    c->slots = outer_slots;
    c->depth = outer_depth;
    c->serial = outer_serial;
    c->terminated = outer_terminated;

    const char *capture_size = "0";
    if (scope.first) {
        append_ir(c,&c->task_types,format(c,"%s = type {",scope.layout));
        for (Capture *item = scope.first; item; item = item->next)
            append_ir(c,&c->task_types,format(c,"%s%s",item->index ? ", " : "",llvm_type(c,item->local->type)));
        append_ir(c,&c->task_types,"}\n");
        capture_size = task_size(c,scope.layout);
    }
    const char *result_size = type->kind == TY_VOID ? "0" : task_size(c,llvm_type(c,type));
    const char *task = reg(c,format(c,"call ptr @ion_task_new(i64 %s, i64 %s, ptr @%s, ptr %s)",
        capture_size,result_size,symbol,drop));
    if (scope.first) {
        const char *captures = reg(c,format(c,"call ptr @ion_task_captures(ptr %s)",task));
        for (Capture *item = scope.first; item; item = item->next) {
            Operand value = read_local(c,local(c,item->local->name));
            const char *dest = field_address(c,scope.layout,captures,item->index);
            store(c,value,dest,0);
            refs(c,value.type,dest,1);
        }
    }
    emit(c,format(c,"call void @ion_task_start(ptr %s)",task));
    return immediate(type_of(c,TY_TASK,type,NULL,0),task);
}
