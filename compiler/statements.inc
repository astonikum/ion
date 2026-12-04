static void statement(Compiler *c);
static void halt_block(Compiler *c);

static int starts_declaration(Compiler *c) {
    if (at(c,"mut") || at(c,"auto")) return 1;
    if (!letter((unsigned char)*word(c))) return 0;
    size_t start = c->pos;
    const char *name = qualified(c);
    int declaration = 0;
    if (type_start(c,name)) {
        if (at(c,"<") && !find_local(c->locals,name) && !outer_local(c->capture,name)) {
            unsigned nesting = 0;
            do {
                if (take(c,"<")) ++nesting;
                else if (take(c,">")) --nesting;
                else ++c->pos;
            } while (nesting && *word(c) && !at(c,";") && !at(c,"{") && !at(c,"}"));
        }
        declaration = letter((unsigned char)*word(c)) || (at(c,"[") && !local(c,name));
    }
    c->pos = start;
    return declaration;
}

static void declaration(Compiler *c) {
    int mutable = take(c,"mut");
    int infer = take(c,"auto");
    Type *type = infer ? NULL : parse_type(c,0,0);
    const char *name = identifier(c);
    if (!infer && take(c,"[")) type = fixed_length(c,type);
    int assigned = take(c,"=");
    Operand v = immediate(&types[TY_VOID],"");
    if (assigned) {
        if (type && type->kind == TY_FIXED && take(c,"{")) {
            v = immediate(type,"zeroinitializer");
            uint64_t n = 0;
            if (!take(c,"}")) {
                do {
                    if (at(c,"}")) break;
                    if (n == type->count) syntax(c,"too many array initializers");
                    Operand element = convert(c,expression(c,1),type->element);
                    v = insert(c,v,element,n++);
                } while (take(c,","));
                need(c,"}");
            }
            if (n != type->count && has_refs(type->element))
                syntax(c,"expected initializer for each array element");
        } else v = expression(c,1);
    }
    if (infer) {
        if (!assigned) syntax(c,"auto requires an initializer");
        type = v.type;
    }
    if (type->kind == TY_RESULT) syntax(c,"result<T> is only allowed as a return type");
    if (type->kind == TY_VOID || type->kind == TY_ERROR_VALUE) syntax(c,"invalid variable type");
    Local *l = declare_local(c,name,type,mutable);
    if (assigned) {
        store(c,convert(c,v,type),l->slot,1);
    } else {
        refs(c,type,l->slot,2);
        store(c,immediate(type,"zeroinitializer"),l->slot,0);
    }
    initialized(c,l,assigned);
}

static int assignment(const char *op) {
    return eq(op,"=") || eq(op,"++") || eq(op,"--") || eq(op,"+=") || eq(op,"-=");
}

static void action(Compiler *c) {
    const char *name = word(c);
    Local *l = local(c,name);
    Operand left;
    if (l && eq(c->tokens[c->pos+1].word,"=")) {
        ++c->pos;
        left = (Operand){.type = l->type, .address = l->slot, .local = l};
    } else left = atom(c);
    if (!assignment(word(c))) {
        if (eq(c->tokens[c->pos-1].word,")")) return;
        syntax(c,"expected assignment or update");
    }
    if (!left.address) syntax(c,"expected an assignable location");
    const char *op = c->tokens[c->pos++].word;
    l = left.local;
    if (l && !l->mutable) {
        if (l->initialized == 1) syntax(c,format(c,"%s is immutable",l->name));
        const char *flag = load(c,&types[TY_BOOL],l->init_slot).ir;
        guard(c,reg(c,format(c,"icmp ne i32 %s, 0",flag)));
    }
    Operand value;
    if (eq(op,"=")) {
        value = expression(c,1);
    } else {
        Operand change = eq(op,"++") || eq(op,"--") ? numeric(c,"1",0) : expression(c,1);
        value = arithmetic(c,left,change,*op == '+' ? "+" : "-");
    }
    store(c,convert(c,value,left.type),left.address,1);
    if (l) initialized(c,l,1);
}

static void scope_end(Compiler *c, Local *parent) {
    if (!c->terminated) {
        for (Local *v = c->locals; v != parent; v = v->next) {
            if (has_refs(v->type)) {
                refs(c,v->type,v->slot,2);
                store(c,immediate(v->type,"zeroinitializer"),v->slot,0);
            }
        }
    }
    c->locals = parent;
    --c->depth;
}

static void block(Compiler *c) {
    need(c,"{");
    if (c->fn->constructor && !c->depth)
        init_base(c,c->fn->owner,at(c,"super") && eq(c->tokens[c->pos+1].word,"(") && take(c,"super"));
    ++c->depth;
    Local *parent = c->locals;
    int dead = 0;
    while (!take(c,"}")) {
        if (!*word(c)) syntax(c,"unterminated block");
        if (c->terminated) { dead = 1; ensure_block(c); }
        statement(c);
    }
    if (dead && !c->terminated) halt_block(c);
    scope_end(c,parent);
}

static void halt_block(Compiler *c) {
    emit(c,"unreachable");
    c->terminated = 1;
}

static int truth(Operand condition) {
    if (eq(condition.ir,"1")) return 1;
    if (eq(condition.ir,"0")) return 0;
    return -1;
}

static void if_statement(Compiler *c) {
    need(c,"(");
    Operand cond = expression(c,1);
    need(c,")");
    const char *yes = fresh(c,"then"), *no = fresh(c,"else"), *done = fresh(c,"if_end");
    State *before = snapshot(c);
    conditional_branch(c,predicate(c,cond),yes,no);
    label(c,yes);
    block(c);
    int yes_done = c->terminated;
    State *after_yes = snapshot(c);
    branch(c,done);
    label(c,no);
    restore(before);
    if (take(c,"else")) {
        if (take(c,"if")) if_statement(c);
        else block(c);
    }
    int no_done = c->terminated;
    branch(c,done);
    label(c,done);
    int known = truth(cond);
    if ((yes_done || known == 0) && (no_done || known == 1)) halt_block(c);
    else if (no_done || known == 1) restore(after_yes);
    else if (!yes_done && known != 0) merge_state(after_yes);
}

static void while_statement(Compiler *c) {
    const char *check = fresh(c,"while_test"), *body = fresh(c,"while_body"), *end = fresh(c,"while_end");
    need(c,"(");
    label(c,check);
    emit(c,"call void @ion_reset(ptr %mark)");
    Operand cond = expression(c,1);
    int always = truth(cond) == 1;
    need(c,")");
    State *before = snapshot(c);
    conditional_branch(c,predicate(c,cond),body,end);
    label(c,body);
    Control control = {c->control,end,check,0};
    c->control = &control;
    block(c);
    c->control = control.outer;
    branch(c,check);
    label(c,end);
    merge_state(before);
    if (always && !control.broke) halt_block(c);
}

static void for_statement(Compiler *c) {
    need(c,"(");
    Local *parent = c->locals;
    ++c->depth;
    if (!at(c,";")) {
        if (starts_declaration(c)) declaration(c);
        else action(c);
    }
    need(c,";");
    const char *check = fresh(c,"for_test"), *body = fresh(c,"for_body");
    const char *next = fresh(c,"for_step"), *end = fresh(c,"for_end");
    label(c,check);
    emit(c,"call void @ion_reset(ptr %mark)");
    Operand cond = at(c,";") ? immediate(&types[TY_BOOL],"1") : expression(c,1);
    need(c,";");
    State *before = snapshot(c);
    conditional_branch(c,predicate(c,cond),body,end);
    Cursor update = cursor(c);
    unsigned parens = 1;
    while (parens) {
        if (!*word(c)) syntax(c,"unterminated for header");
        if (at(c,"(")) ++parens;
        if (at(c,")")) --parens;
        ++c->pos;
    }
    label(c,body);
    Control control = {c->control,end,next,0};
    c->control = &control;
    block(c);
    c->control = control.outer;
    Cursor after = cursor(c);
    label(c,next);
    emit(c,"call void @ion_reset(ptr %mark)");
    seek(c,update);
    if (!at(c,")")) action(c);
    need(c,")");
    seek(c,after);
    branch(c,check);
    label(c,end);
    merge_state(before);
    scope_end(c,parent);
    if (truth(cond) == 1 && !control.broke) halt_block(c);
}

static void foreach_statement(Compiler *c) {
    need(c,"(");
    Type *type = parse_type(c,0,0);
    const char *name = identifier(c);
    need(c,"in");
    Local *parent = c->locals;
    State *before = snapshot(c);
    ++c->depth;
    Operand source = expression(c,1);
    int range = take(c,"..");
    Type *counter_type = &types[TY_U64];
    Operand start = immediate(counter_type,"0"), stop;
    if (range) {
        if (!integer(type)) syntax(c,"foreach range requires integer elements");
        counter_type = type;
        start = convert(c,source,type);
        stop = convert(c,expression(c,1),type);
    } else {
        if (source.type->kind != TY_FIXED || !same(source.type->element,type))
            syntax(c,"foreach array element type mismatch");
        if (!source.address) {
            Local *snapshot = declare_local(c,"$foreach",source.type,0);
            source.address = snapshot->slot;
            store(c,source,source.address,1);
        }
        stop = immediate(counter_type,format(c,"%" PRIu64,source.type->count));
    }
    need(c,")");
    Local *loop_value = declare_local(c,name,type,0);
    const char *counter = slot(c,counter_type,0);
    store(c,start,counter,0);
    const char *check = fresh(c,"each_test"), *body = fresh(c,"each_body");
    const char *next = fresh(c,"each_step"), *end = fresh(c,"each_end");
    label(c,check);
    Operand index = load(c,counter_type,counter);
    conditional_branch(c,compare_numeric(c,index,stop,"<"),body,end);
    label(c,body);
    store(c,range ? index : item(c,source,index),loop_value->slot,1);
    initialized(c,loop_value,1);
    Control control = {c->control,end,next,0};
    c->control = &control;
    block(c);
    c->control = control.outer;
    label(c,next);
    store(c,arithmetic(c,index,immediate(counter_type,"1"),"+"),counter,0);
    branch(c,check);
    label(c,end);
    scope_end(c,parent);
    merge_state(before);
}

static void switch_statement(Compiler *c) {
    need(c,"(");
    Operand selected = expression(c,1);
    need(c,")");
    need(c,"{");
    int result = selected.type->kind == TY_RESULT, tags = 0, fallback = 0, every_arm_exits = 1;
    if (!result && !integer(selected.type) && selected.type->kind != TY_BOOL && selected.type->kind != TY_ENUM)
        syntax(c,"switch expects an integer, enum or result");
    const char *code = result ? extract(c,selected,0) : NULL;
    const char *end = fresh(c,"switch_end"), *default_body = NULL;
    Control control = {c->control,end,NULL,0};
    c->control = &control;
    State *before = snapshot(c), *joined = NULL;
    while (!take(c,"}")) {
        restore(before);
        ++c->depth;
        Local *parent = c->locals;
        const char *next = NULL, *name = NULL;
        int ok = 0;
        if (take(c,"default")) {
            if (fallback) syntax(c,"duplicate default case");
            fallback = 1;
            default_body = fresh(c,"case_default");
            next = fresh(c,"case_next");
            branch(c,next);
            label(c,default_body);
        }
        else {
            need(c,"case");
            const char *match;
            if (result) {
                ok = take(c,"ok");
                if (!ok) need(c,"error");
                int tag = ok ? 1 : 2;
                if (tags & tag) syntax(c,"duplicate result case");
                tags |= tag;
                need(c,"(");
                if (!at(c,")")) name = identifier(c);
                need(c,")");
                match = reg(c,format(c,"icmp %s ptr %s, null",ok ? "eq" : "ne",code));
            } else {
                Operand choice = convert(c,expression(c,1),selected.type);
                match = compare_numeric(c,selected,choice,"==");
            }
            const char *body = fresh(c,"case");
            next = fresh(c,"case_next");
            conditional_branch(c,match,body,next);
            label(c,body);
        }
        need(c,":");
        if (name) {
            Operand data;
            if (ok) {
                if (selected.type->element->kind == TY_VOID) syntax(c,"result<void> has no success value");
                data = immediate(selected.type->element,extract(c,selected,2));
            } else {
                data = immediate(&types[TY_ERROR_VALUE],"zeroinitializer");
                data = insert(c,data,immediate(&types[TY_STRING],code),0);
                data = insert(c,data,immediate(&types[TY_STRING],extract(c,selected,1)),1);
            }
            Local *v = declare_local(c,name,data.type,0);
            store(c,data,v->slot,1);
            initialized(c,v,1);
        }
        while (!at(c,"case") && !at(c,"default") && !at(c,"}")) {
            if (!*word(c)) syntax(c,"unterminated switch");
            if (c->terminated) syntax(c,"unreachable statement");
            statement(c);
        }
        if (!c->terminated) every_arm_exits = 0;
        scope_end(c,parent);
        if (joined) {
            for (State *s = joined; s; s = s->next)
                if (s->local->initialized != s->initialized) s->initialized = -1;
        } else joined = snapshot(c);
        branch(c,end);
        if (next) label(c,next);
    }
    c->control = control.outer;
    if (result && tags != 3 && !fallback) syntax(c,"missing result case");
    int exhaustive = fallback || (result && tags == 3);
    if (fallback) branch(c,default_body);
    else if (result) halt_block(c);
    else branch(c,end);
    label(c,end);
    if (joined) {
        restore(joined);
        if (!exhaustive) merge_state(before);
    }
    if (exhaustive && every_arm_exits && !control.broke) halt_block(c);
}

static void return_statement(Compiler *c) {
    Type *type = c->fn->type;
    int constructor = (at(c,"ok") || at(c,"error")) && eq(c->tokens[c->pos+1].word,"(");
    if (type && type->kind == TY_RESULT) {
        if (!constructor) syntax(c,"result<T> requires return ok(...) or return error(...)");
        return_value(c,construct_result(c));
        return;
    }
    if (constructor) syntax(c,"ok(...) and error(...) are only allowed in a result<T> return");
    int bare = at(c,";") || at(c,"}") || at(c,"") ||
        c->tokens[c->pos].line > c->tokens[c->pos - 1].line;
    if (!type || c->fn->infer_return) {
        Operand value = bare ? immediate(&types[TY_VOID],"") : expression(c,1);
        if (!type) {
            if (value.type->kind == TY_RESULT || value.type->kind == TY_ERROR_VALUE)
                syntax(c,"lambda requires an explicit result return type");
            c->fn->type = type = value.type;
        }
        if ((type->kind == TY_VOID) != (value.type->kind == TY_VOID))
            syntax(c,"lambda cannot mix void and value returns");
        return_value(c,value);
    } else if (type->kind == TY_VOID) return_value(c,immediate(type,""));
    else return_value(c,expression(c,1));
}

static void statement(Compiler *c) {
    if (++c->statement_depth > 256) syntax(c,"statement nesting exceeds 256 levels");
    emit(c,"call void @ion_reset(ptr %mark)");
    if (take(c,"if")) if_statement(c);
    else if (take(c,"while")) while_statement(c);
    else if (take(c,"for")) for_statement(c);
    else if (take(c,"foreach")) foreach_statement(c);
    else if (take(c,"switch")) switch_statement(c);
    else if (take(c,"return")) {
        return_statement(c);
        finish(c);
    } else if (at(c,"break") || at(c,"continue")) {
        int continuing = take(c,"continue");
        if (!continuing) need(c,"break");
        Control *control = c->control;
        while (continuing && control && !control->next) control = control->outer;
        if (!control) syntax(c,"loop control outside applicable statement");
        if (!continuing) control->broke = 1;
        branch(c,continuing ? control->next : control->stop);
        finish(c);
    } else if (at(c,"{")) block(c);
    else if (at(c,"try") || at(c,"async") || at(c,"await")) {
        atom(c);
        finish(c);
    }
    else if (!take(c,";")) {
        if (starts_declaration(c)) declaration(c);
        else action(c);
        finish(c);
    }
    --c->statement_depth;
}

static void emit_callable(Compiler *c, Function *f, CaptureScope *closure) {
    Ir parameters = {0};
    int receiver = f->owner && !f->is_static && !closure;
    if (closure) append_ir(c,&parameters,"ptr %captures");
    if (receiver) {
        append_ir(c,&parameters,"ptr %self");
        Local *v = declare_local(c,"this",&f->owner->type,0);
        store(c,immediate(v->type,"%self"),v->slot,1);
        initialized(c,v,1);
    }
    for (size_t i = 0; i < f->count; ++i) {
        Parameter p = f->params[i];
        append_ir(c,&parameters,format(c,"%s%s %%arg%zu",i || receiver || closure ? ", " : "",llvm_type(c,p.type),i));
        Local *v = declare_local(c,p.name,p.type,p.mutable);
        store(c,immediate(p.type,format(c,"%%arg%zu",i)),v->slot,1);
        initialized(c,v,1);
    }
    if (f->body) block(c);
    else init_base(c,f->owner,0);
    if (!f->type) f->type = &types[TY_VOID];
    const char *result = llvm_type(c,f->type);
    if (f->type->kind != TY_VOID) append_ir(c,&c->slots,format(c,
        "  %%return = alloca %s\n  store %s zeroinitializer, ptr %%return\n",result,result));
    if (!c->terminated && f->type->kind != TY_VOID)
        syntax(c,format(c,"%s may exit without returning a value",f->name));
    label(c,"exit");
    for (Local *v = c->allocated; v; v = v->allocated) refs(c,v->type,v->slot,2);
    emit(c,"call void @ion_reset(ptr %mark)");
    if (f->type->kind == TY_VOID) emit(c,"ret void");
    else {
        refs(c,f->type,"%return",0);
        refs(c,f->type,"%return",2);
        Operand v = load(c,f->type,"%return");
        emit(c,format(c,"ret %s %s",result,v.ir));
    }
    Ir function = {0};
    append_ir(c,&function,format(c,"define internal %s @%s(%s) {\nentry:\n  %%mark = call ptr @ion_mark()\n",
        result,f->symbol,contents(&parameters)));
    append_ir(c,&function,contents(&c->slots));
    if (closure) append_ir(c,&function,contents(&closure->setup));
    append_ir(c,&function,contents(&c->body));
    append_ir(c,&function,"}\n\n");
    append_ir(c,closure ? &c->workers : &c->output,contents(&function));
}

static void emit_function(Compiler *c, Function *f) {
    c->fn = f;
    c->module = f->module;
    seek(c,(Cursor){f->module->tokens,f->body,f->module->count,(const char*)f->module->path->bytes});
    c->body = c->slots = (Ir){0};
    c->locals = c->allocated = NULL;
    c->control = NULL;
    c->serial = c->depth = c->terminated = 0;
    emit_callable(c,f,NULL);
}
