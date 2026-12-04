static Operand lambda_value(Compiler *c) {
    Function *outer_fn = c->fn;
    Function worker = {.name = "lambda", .symbol = format(c,"ion.lambda.%u",++c->global_id),
        .owner = outer_fn->owner, .is_static = outer_fn->is_static};
    read_parameters(c,&worker);
    Type *parameters[128];
    for (size_t i = 0; i < worker.count; ++i) {
        Parameter p = worker.params[i];
        if (p.moved) syntax(c,"lambda parameters cannot use move");
        if (eq(p.name,"this") || eq(p.name,"super")) syntax(c,"reserved parameter name");
        parameters[i] = p.type;
    }
    need(c,"->");
    worker.infer_return = at(c,"{");
    if (!worker.infer_return) worker.type = parse_type(c,0,1);
    worker.body = c->pos;

    Local *outer_locals = c->locals, *outer_allocated = c->allocated;
    Control *outer_control = c->control;
    Ir outer_body = c->body, outer_slots = c->slots;
    unsigned outer_depth = c->depth, outer_serial = c->serial;
    int outer_terminated = c->terminated;
    CaptureScope scope = {.parent = c->capture, .outer = outer_locals, .closure = 1,
        .layout = format(c,"%%%s.env",worker.symbol)};
    scope.last = &scope.first;
    c->capture = &scope;
    c->fn = &worker;
    c->locals = c->allocated = NULL;
    c->control = NULL;
    c->body = c->slots = (Ir){0};
    c->depth = c->serial = c->terminated = 0;

    emit_callable(c,&worker,&scope);
    append_ir(c,&c->task_types,format(c,"%s = type {i64, i64, ptr, ptr",scope.layout));
    for (Capture *item = scope.first; item; item = item->next)
        append_ir(c,&c->task_types,format(c,", %s",llvm_type(c,item->local->type)));
    append_ir(c,&c->task_types,"}\n");

    const char *drop = format(c,"@%s.drop",worker.symbol);
    c->slots = c->body = (Ir){0};
    for (Capture *item = scope.first; item; item = item->next) {
        Type *type = item->local->type;
        if (has_refs(type)) refs(c,type,field_address(c,scope.layout,"%captures",item->index),2);
    }
    emit(c,"ret void");
    append_ir(c,&c->workers,format(c,"define internal void %s(ptr %%captures) {\nentry:\n%s%s}\n\n",
        drop,contents(&c->slots),contents(&c->body)));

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

    declare_ir(c,"ptr","ion_object_new","i64, ptr");
    const char *closure = reg(c,format(c,"call ptr @ion_object_new(i64 %s, ptr %s)",
        task_size(c,scope.layout),drop));
    emit(c,format(c,"store ptr @%s, ptr %s",worker.symbol,field_address(c,scope.layout,closure,3)));
    for (Capture *item = scope.first; item; item = item->next) {
        Operand value = read_local(c,local(c,item->local->name));
        const char *dest = field_address(c,scope.layout,closure,item->index);
        store(c,value,dest,0);
        refs(c,value.type,dest,1);
    }
    return immediate(function_type(c,worker.type,parameters,worker.count),closure);
}
