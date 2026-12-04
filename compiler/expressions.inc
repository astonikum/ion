static Operand expression(Compiler *c, int minimum);

static Operand item(Compiler *c, Operand aggregate, Operand index) {
    if (aggregate.type->kind != TY_FIXED || !integer(index.type)) syntax(c,"expected fixed array and integer index");
    Type *type = aggregate.type->element;
    if (!aggregate.address) {
        aggregate.address = slot(c,aggregate.type,0);
        store(c,aggregate,aggregate.address,0);
    }
    index = cast(c,index,&types[TY_U64]);
    guard(c,reg(c,format(c,"icmp uge i64 %s, %" PRIu64,index.ir,aggregate.type->count)));
    const char *address = reg(c,format(c,"getelementptr %s, ptr %s, i64 0, i64 %s",
                                      llvm_type(c,aggregate.type),aggregate.address,index.ir));
    Operand v = load(c,type,address);
    v.local = aggregate.local;
    return v;
}

static Operand construct(Compiler *c, const char *name, Operand *args, size_t count) {
    if (eq(name,"ok")) {
        if (count > 1 || (count && (args[0].type->kind == TY_VOID || args[0].type->kind == TY_FIXED ||
                                  args[0].type->kind == TY_RESULT || args[0].type->kind == TY_ERROR_VALUE)))
            syntax(c,"ok expects zero arguments or one scalar");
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

static int type_start(const char *id) {
    if (scalar_kind(id) >= 0 || eq(id,"strings") || eq(id,"result")) return 1;
    for (int kind = TY_ARRAY; kind <= TY_MAP; ++kind) if (eq(id,type_names[kind])) return 1;
    return 0;
}

static Operand parse_call(Compiler *c, const char *name) {
    Type *generic[2];
    size_t ng = 0;
    if (take(c,"<")) {
        do {
            if (ng == 2) syntax(c,"too many type arguments");
            generic[ng++] = parse_type(c,0);
        } while (take(c,","));
        need(c,">");
    }
    Operand args[129];
    size_t n = 0;
    need(c,"(");
    if (!take(c,")")) {
        do {
            if (n == 128) syntax(c,"too many function arguments");
            args[n++] = expression(c,1);
        } while (take(c,","));
        need(c,")");
    }
    if (eq(name,"ok") || eq(name,"error")) {
        if (ng) syntax(c,"unexpected generic arguments");
        return construct(c,name,args,n);
    }
    int k = scalar_kind(name);
    if (k >= TY_I8 && k <= TY_F64 && n == 1 && !ng) return cast(c,args[0],&types[k]);
    Resolved r = resolve(c,c->module,name,0,0);
    if (r.standard) return standard_call(c,r.standard,generic,ng,args,n);
    if (ng || n != r.fn->count) syntax(c,format(c,"wrong number of arguments for %s",name));
    for (size_t i = 0; i < n; ++i) {
        if (r.fn->params[i].moved && !args[i].moved) syntax(c,"argument requires explicit move");
        args[i] = convert(c,args[i],r.fn->params[i].type);
    }
    return invoke(c,r.fn->type,r.fn->symbol,args,n);
}

static Operand atom(Compiler *c) {
    if (++c->expression_depth > 256) syntax(c,"expression nesting exceeds 256 levels");
    Operand r;
    if (take(c,"try")) r = try_value(c,atom(c));
    else if (take(c,"!")) r = bool_value(c,reg(c,format(c,"xor i1 %s, true",predicate(c,atom(c)))));
    else if (take(c,"(")) {
        r = expression(c,1);
        need(c,")");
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
            const char *name = qualified(c);
            if (at(c,"(") || (at(c,"<") && type_start(c->tokens[c->pos+1].word))) {
                if (move) syntax(c,"move expects a variable");
                r = parse_call(c,name);
            } else {
                const char *field;
                const char *base = head(c,name,&field);
                Local *v = local(c,base);
                if (!v) syntax(c,format(c,"unknown variable: %s",base));
                require_initialized(c,v);
                r = load(c,v->type,v->slot);
                r.local = v;
                if (*field) {
                    if (move || v->type->kind != TY_ERROR_VALUE || (!eq(field,"code") && !eq(field,"message")))
                        syntax(c,"invalid field access");
                    r = immediate(&types[TY_STRING],extract(c,r,eq(field,"message")));
                } else if (move) {
                    if (at(c,"[")) syntax(c,"cannot move an individual array element");
                    refs(c,v->type,v->slot,0);
                    refs(c,v->type,v->slot,2);
                    store(c,immediate(v->type,"zeroinitializer"),v->slot,0);
                    initialized(c,v,0);
                    r.local = NULL;
                    r.address = NULL;
                    r.moved = 1;
                }
            }
        }
    }
    while (take(c,"[")) {
        Operand index = expression(c,1);
        need(c,"]");
        r = item(c,r,index);
    }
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
    if (a.literal && (!b.literal || (floating(b.type) && !floating(a.type)))) a = convert(c,a,b.type);
    b = convert(c,b,a.type);
    Type *t = a.type;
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
