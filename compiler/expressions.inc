static Operand expression(Compiler *c, int minimum);
static Operand async_value(Compiler *c);
static Operand lambda_value(Compiler *c);

static Operand item(Compiler *c, Operand aggregate, Operand index) {
    if (aggregate.type->kind != TY_FIXED || !integer(index.type)) syntax(c,"expected fixed array and integer index");
    Type *type = aggregate.type->element;
    int temporary = !aggregate.address;
    if (temporary) {
        aggregate.address = slot(c,aggregate.type,0);
        store(c,aggregate,aggregate.address,0);
    }
    index = cast(c,index,&types[TY_U64]);
    guard(c,reg(c,format(c,"icmp uge i64 %s, %" PRIu64,index.ir,aggregate.type->count)));
    const char *address = reg(c,format(c,"getelementptr %s, ptr %s, i64 0, i64 %s",
                                      llvm_type(c,aggregate.type),aggregate.address,index.ir));
    Operand v = load(c,type,address);
    v.local = aggregate.local;
    v.member = aggregate.member;
    refs(c,v.type,address,0);
    if (temporary) v.address = NULL;
    return v;
}

static int type_start(Compiler *c, const char *id) {
    if (scalar_kind(id) >= 0 || eq(id,"strings") || eq(id,"result") || eq(id,"task") || eq(id,"fn") ||
        resolve_type(c,c->module,id,0,0)) return 1;
    for (int kind = TY_ARRAY; kind <= TY_MAP; ++kind) if (eq(id,type_names[kind])) return 1;
    return 0;
}

static size_t read_arguments(Compiler *c, Operand *args) {
    size_t count = 0;
    need(c,"(");
    if (!take(c,")")) {
        do {
            if (count == 128) syntax(c,"too many function arguments");
            args[count++] = expression(c,1);
        } while (take(c,","));
        need(c,")");
    }
    return count;
}

static Operand construct_result(Compiler *c) {
    const char *name = identifier(c);
    Operand args[129];
    size_t count = read_arguments(c,args);
    if (eq(name,"ok")) {
        if (count > 1 || (count && (args[0].type->kind == TY_VOID || args[0].type->kind == TY_FIXED ||
                                  args[0].type->kind == TY_RESULT || args[0].type->kind == TY_ERROR_VALUE)))
            syntax(c,"ok expects zero arguments or one success value");
        Type *type = type_of(c,TY_RESULT,count ? args[0].type : &types[TY_VOID],NULL,0);
        Operand r = immediate(type,"zeroinitializer");
        if (count) {
            r = insert(c,r,args[0],2);
            r.literal = args[0].literal;
        }
        return r;
    }
    if (count == 1 && args[0].type->kind == TY_ERROR_VALUE) return args[0];
    if (count == 1) {
        args[1] = args[0];
        args[0] = string_value(c,from("error"));
        count = 2;
    }
    if (count != 2 || args[0].type->kind != TY_STRING || args[1].type->kind != TY_STRING)
        syntax(c,"error expects a message or a code and message");
    Operand r = insert(c,immediate(&types[TY_ERROR_VALUE],"zeroinitializer"),args[0],0);
    return insert(c,r,args[1],1);
}

static Operand parse_call(Compiler *c, const char *name) {
    if (eq(name,"ok") || eq(name,"error"))
        syntax(c,"ok(...) and error(...) are only allowed in a result<T> return");
    if (eq(name,"result")) syntax(c,"construct a result with return ok(...) or return error(...)");
    Type *generic[2];
    size_t ng = 0;
    if (take(c,"<")) {
        do {
            if (ng == 2) syntax(c,"too many type arguments");
            generic[ng++] = parse_type(c,0,0);
        } while (take(c,","));
        need(c,">");
    }
    Operand args[129];
    size_t count = read_arguments(c,args);
    int k = scalar_kind(name);
    if (k == TY_C_PTR) {
        if (count || ng) syntax(c,"c_ptr() takes no arguments");
        return immediate(&types[TY_C_PTR],"null");
    }
    if (k >= TY_I8 && k <= TY_F64 && count == 1 && !ng) return cast(c,args[0],&types[k]);
    for (int kind = TY_ARRAY; kind <= TY_MAP; ++kind)
        if (eq(name,type_names[kind])) return collection_new(c,kind,generic,ng,count);
    if (eq(name,"strings")) {
        if (ng) syntax(c,"strings does not take type arguments");
        return collection_new(c,TY_ARRAY,generic,0,count);
    }
    if (eq(name,"string")) {
        if (ng || count > 1) syntax(c,"invalid string constructor");
        return count ? convert(c,args[0],&types[TY_STRING]) : string_value(c,from(""));
    }
    if (!strncmp(name,"string.from_",12)) {
        const Native *f = native_function(format(c,"str.%s",name+7));
        if (f) {
            if (ng) syntax(c,"unexpected generic arguments");
            return native_call(c,f,name,args,count);
        }
    }
    Nominal *t = resolve_type(c,c->module,name,0,0);
    if (t) {
        if (ng || t->type.kind == TY_ENUM) syntax(c,"invalid type construction");
        if (t->type.kind == TY_CLASS) {
            Function *f = constructor_for(c,t,args,count);
            Operand receiver = new_object(c,t);
            invoke_function(c,f,args,count,receiver,1);
            return receiver;
        }
        if (count != t->fields) syntax(c,format(c,"wrong number of fields for %s",name));
        Operand value = immediate(&t->type,"zeroinitializer");
        for (Member *m = t->members; m; m = m->next)
            value = insert(c,value,convert(c,args[m->index],m->type),m->index);
        return value;
    }
    const char *dot = strrchr(name,'.');
    if (dot) {
        t = resolve_type(c,c->module,spread(c,name,(size_t)(dot-name)),0,0);
        if (t) {
            if (ng) syntax(c,"unexpected generic arguments");
            Function *f = method_for(c,t,dot+1,args,count,1);
            return invoke_function(c,f,args,count,(Operand){0},1);
        }
    }
    Resolved r = resolve(c,c->module,name,0,0);
    if (r.standard) return standard_call(c,r.standard,generic,ng,args,count);
    if (ng) syntax(c,"unexpected generic arguments");
    Candidate *list = NULL;
    for (Function *f = r.functions; f; f = f->next)
        if (eq(r.name,f->name) && (!r.external || f->public)) consider(c,&list,f,args,count);
    return invoke_function(c,select_overload(c,name,list),args,count,(Operand){0},1);
}

static Operand field_access(Compiler *c, Operand value, const char *name) {
    if (value.type->kind == TY_ERROR_VALUE && (eq(name,"code") || eq(name,"message")))
        return immediate(&types[TY_STRING],extract(c,value,eq(name,"message")));
    Nominal *owner = NULL;
    Member *field = (value.type->kind == TY_CLASS || value.type->kind == TY_STRUCT) ?
        member(value.type->nominal,name,&owner) : NULL;
    if (!field || !accessible(c,owner,field->public))
        syntax(c,format(c,"unknown or inaccessible field: %s",name));
    int object = value.type->kind == TY_CLASS;
    if (object) guard_null(c,value);
    const char *base = object ? value.ir : value.address;
    Operand result = base ? load(c,field->type,field_address(c,owner->layout,base,field->index)) :
        immediate(field->type,extract(c,value,field->index));
    result.local = object ? NULL : value.local;
    result.member = 1;
    if (result.address) refs(c,result.type,result.address,0);
    return result;
}

static Operand method_call(Compiler *c, Operand receiver, const char *name, int direct) {
    Type *type = receiver.type;
    if (type->kind == TY_CLASS || type->kind == TY_STRING || collection_type(type)) guard_null(c,receiver);
    Operand args[130] = {receiver};
    size_t count = read_arguments(c,args+1);
    if (type->kind == TY_CLASS) {
        Function *f = method_for(c,type->nominal,name,args+1,count,0);
        return invoke_function(c,f,args+1,count,receiver,direct);
    }
    if (collection_type(type)) return collection_call(c,type->kind,name,args,count+1);
    if (type->kind == TY_FIXED && eq(name,"len")) {
        if (count) syntax(c,"wrong number of arguments for len");
        return collection_call(c,TY_ARRAY,name,args,1);
    }
    if (type->kind == TY_STRING) {
        const Native *f = native_function(format(c,"str.%s",name));
        if (f && f->params[0] == 's') return native_call(c,f,format(c,"string.%s",name),args,count+1);
    }
    syntax(c,format(c,"unknown method %s on %s",name,type_name(type)));
}

static Operand read_local(Compiler *c, Local *v) {
    require_initialized(c,v);
    Operand result = load(c,v->type,v->slot);
    result.local = v;
    return result;
}

static void init_base(Compiler *c, Nominal *owner, int explicit) {
    Nominal *base = owner->base;
    if (!base) {
        if (explicit) syntax(c,"super constructor requires a base class");
        return;
    }
    Operand args[129];
    size_t count = explicit ? read_arguments(c,args) : 0;
    Function *f = constructor_for(c,base,args,count);
    invoke_function(c,f,args,count,read_local(c,local(c,"this")),1);
    if (explicit) finish(c);
}

static int cast_kind(Compiler *c) {
    int kind = scalar_kind(word(c));
    if (kind < TY_I8 || kind > TY_F64 || !eq(c->tokens[c->pos+1].word,")")) return -1;
    if (local(c,word(c))) {
        unsigned char next = c->tokens[c->pos+2].word[0];
        if (!letter(next) && !digit(next) && next != '"' && next != '(' && next != '!') return -1;
    }
    return kind;
}

static int starts_lambda(Compiler *c) {
    unsigned depth = 1;
    for (size_t i = c->pos + 1; i < c->token_count; ++i) {
        const char *token = c->tokens[i].word;
        if (eq(token,"(")) ++depth;
        else if (eq(token,")") && !--depth) return eq(c->tokens[i+1].word,"->");
    }
    return 0;
}

static Operand atom(Compiler *c) {
    if (++c->expression_depth > 256) syntax(c,"expression nesting exceeds 256 levels");
    Operand r;
    if (at(c,"(") && starts_lambda(c)) r = lambda_value(c);
    else if (take(c,"async")) r = async_value(c);
    else if (take(c,"await")) {
        Operand task = atom(c);
        if (task.type->kind != TY_TASK) syntax(c,"await expects a task");
        guard_null(c,task);
        const char *result = reg(c,format(c,"call ptr @ion_task_await(ptr %s)",task.ir));
        Type *type = task.type->element;
        if (type->kind == TY_VOID) r = immediate(type,"");
        else {
            refs(c,type,result,0);
            r = load(c,type,result);
        }
    }
    else if (take(c,"try")) r = try_value(c,atom(c));
    else if (take(c,"!")) r = bool_value(c,reg(c,format(c,"xor i1 %s, true",predicate(c,atom(c)))));
    else if (take(c,"(")) {
        int kind = cast_kind(c);
        if (kind >= 0) {
            c->pos += 2;
            Type *type = &types[kind];
            r = immediate(type,cast(c,atom(c),type).ir);
        } else {
            r = expression(c,1);
            need(c,")");
        }
    } else {
        int negative = take(c,"-");
        if (digit((unsigned char)*word(c))) r = numeric(c,c->tokens[c->pos++].word,negative);
        else if (negative) {
            Operand v = atom(c);
            const char *t = llvm_type(c,v.type);
            if (floating(v.type)) r = immediate(v.type,reg(c,format(c,"fneg %s %s",t,v.ir)));
            else if (integer(v.type)) r = immediate(v.type,reg(c,format(c,"sub %s 0, %s",t,v.ir)));
            else syntax(c,"expected a numeric operand");
        } else if (*word(c) == '"') r = string_value(c,decode(c,c->tokens[c->pos++].word));
        else if (take(c,"true")) r = immediate(&types[TY_BOOL],"1");
        else if (take(c,"false")) r = immediate(&types[TY_BOOL],"0");
        else {
            int move = take(c,"move");
            const char *base = word(c);
            Local *v = local(c,base);
            int super = eq(base,"super") && c->fn->owner && !c->fn->is_static && !v;
            if (v || super) {
                identifier(c);
                if (super) {
                    if (move || !c->fn->owner->base) syntax(c,"invalid super access");
                    r = convert(c,read_local(c,local(c,"this")),&c->fn->owner->base->type);
                    need(c,".");
                    const char *name = identifier(c);
                    int called = at(c,"(");
                    r = called ? method_call(c,r,name,1) : field_access(c,r,name);
                    r.called = called;
                } else {
                    r = read_local(c,v);
                    if (move) {
                        if (at(c,"(")) syntax(c,"move expects a variable");
                        if (c->capture && !find_local(c->locals,base))
                            syntax(c,"cannot move a captured variable");
                        if (at(c,"[") || at(c,".") || (c->fn->owner && eq(v->name,"this")))
                            syntax(c,"move expects an ordinary variable");
                        refs(c,v->type,v->slot,0);
                        refs(c,v->type,v->slot,2);
                        store(c,immediate(v->type,"zeroinitializer"),v->slot,0);
                        initialized(c,v,0);
                        r.local = NULL;
                        r.address = NULL;
                        r.moved = 1;
                    }
                }
            } else {
                const char *name = qualified(c);
                if (move) syntax(c,"move expects a variable");
                if (at(c,"(") || (at(c,"<") && type_start(c,c->tokens[c->pos+1].word))) {
                    r = parse_call(c,name);
                    r.called = 1;
                } else {
                    const char *dot = strrchr(name,'.');
                    Nominal *t = dot ? resolve_type(c,c->module,spread(c,name,(size_t)(dot-name)),0,0) : NULL;
                    Member *variant = t && t->type.kind == TY_ENUM ? member(t,dot+1,NULL) : NULL;
                    if (!variant) syntax(c,format(c,"unknown variable or enum member: %s",name));
                    r = immediate(&t->type,format(c,"%" PRId64,variant->value));
                }
            }
        }
    }
    for (;;) {
        if (take(c,"[")) {
            Operand index = expression(c,1);
            need(c,"]");
            r = item(c,r,index);
        } else if (take(c,".")) {
            const char *name = identifier(c);
            int called = at(c,"(");
            r = called ? method_call(c,r,name,0) : field_access(c,r,name);
            r.called = called;
        } else if (r.type->kind == TY_FN && at(c,"(")) {
            guard_null(c,r);
            const char *hold = slot(c,r.type,0);
            store(c,r,hold,0);
            refs(c,r.type,hold,0);
            const char *target = load(c,&types[TY_C_PTR],
                field_address(c,"{i64, i64, ptr, ptr}",r.ir,3)).ir;
            Operand args[129] = {r};
            size_t count = read_arguments(c,args+1);
            if (count != r.type->count) syntax(c,"wrong number of lambda arguments");
            for (size_t i = 0; i < count; ++i)
                args[i+1] = convert(c,args[i+1],r.type->parameters[i]);
            r = invoke(c,r.type->element,target,args,count+1);
            r.called = 1;
        } else break;
    }
    if (r.member && !at(c,"=") &&
        (r.type->kind == TY_STRING || r.type->kind == TY_CLASS || collection_type(r.type)))
        guard_null(c,r);
    --c->expression_depth;
    return r;
}

static int precedence(const char *op) {
    if (eq(op,"||")) return 1;
    if (eq(op,"&&")) return 2;
    if (eq(op,"==") || eq(op,"!=")) return 3;
    if (eq(op,"<") || eq(op,"<=") || eq(op,">") || eq(op,">=")) return 4;
    if (eq(op,"+") || eq(op,"-")) return 5;
    if (eq(op,"*") || eq(op,"/") || eq(op,"%")) return 6;
    return 0;
}

static Operand arithmetic(Compiler *c, Operand a, Operand b, const char *op) {
    int p = precedence(op);
    if (a.type->kind == TY_STRING && b.type->kind == TY_STRING) {
        Operand pair[] = {a,b};
        if (eq(op,"+")) return invoke(c,&types[TY_STRING],"ion_concat",pair,2);
        if (p == 3 || p == 4) {
            Operand cmp = invoke(c,&types[TY_I32],"ion_compare",pair,2);
            return bool_value(c,compare_numeric(c,cmp,immediate(&types[TY_I32],"0"),op));
        }
        syntax(c,"invalid string operator");
    }
    if (p == 3 && a.type->kind == TY_CLASS && b.type->kind == TY_CLASS &&
        inheritance_distance(a.type->nominal,b.type->nominal) >= 0)
        a = convert(c,a,b.type);
    if (a.literal && (!b.literal || (floating(b.type) && !floating(a.type)))) a = convert(c,a,b.type);
    b = convert(c,b,a.type);
    Type *t = a.type;
    if (p == 3 && (t->kind == TY_CLASS || t->kind == TY_ENUM || t->kind == TY_C_PTR))
        return bool_value(c,compare_numeric(c,a,b,op));
    if ((p == 3 || p == 4) && (integer(t) || floating(t) || t->kind == TY_BOOL))
        return bool_value(c,compare_numeric(c,a,b,op));
    if (!integer(t) && !floating(t)) syntax(c,"expected numeric operands");
    int fp = floating(t), uns = unsigned_type(t);
    const char *instruction = NULL;
    if (eq(op,"+")) instruction = fp ? "fadd" : "add";
    else if (eq(op,"-")) instruction = fp ? "fsub" : "sub";
    else if (eq(op,"*")) instruction = fp ? "fmul" : "mul";
    else if (eq(op,"/") || eq(op,"%")) {
        int div = eq(op,"/");
        instruction = div ? (fp ? "fdiv" : uns ? "udiv" : "sdiv") :
            (fp ? "frem" : uns ? "urem" : "srem");
        if (!fp) {
            guard(c,compare_numeric(c,b,immediate(t,"0"),"=="));
            if (!uns) {
                const char *neg_one = compare_numeric(c,b,immediate(t,"-1"),"==");
                if (div) {
                    const char *min = format(c,"-%" PRIu64,UINT64_C(1) << (bits(t)-1));
                    const char *is_min = compare_numeric(c,a,immediate(t,min),"==");
                    guard(c,reg(c,format(c,"and i1 %s, %s",neg_one,is_min)));
                } else b = choose(c,immediate(t,"1"),b,neg_one);
            }
        }
    }
    if (!instruction) syntax(c,"unsupported numeric operator");
    return immediate(t,reg(c,format(c,"%s %s %s, %s",instruction,llvm_type(c,t),a.ir,b.ir)));
}

static Operand expression(Compiler *c, int minimum) {
    Operand a = atom(c);
    int priority;
    while ((priority = precedence(word(c))) >= minimum) {
        const char *op = c->tokens[c->pos++].word;
        if (priority <= 2) {
            int either = priority == 1;
            const char *destination = slot(c,&types[TY_BOOL],0);
            store(c,immediate(&types[TY_BOOL],either ? "1" : "0"),destination,0);
            const char *rhs = fresh(c,"logic"), *done = fresh(c,"logic_end");
            conditional_branch(c,predicate(c,a),either ? done : rhs,either ? rhs : done);
            label(c,rhs);
            Operand b = expression(c,priority+1);
            store(c,bool_value(c,predicate(c,b)),destination,0);
            branch(c,done);
            label(c,done);
            a = load(c,&types[TY_BOOL],destination);
        } else {
            Operand b = expression(c,priority+1);
            a = arithmetic(c,a,b,op);
        }
    }
    return a;
}
