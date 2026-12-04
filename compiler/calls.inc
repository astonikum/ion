static Type *abi_type(Compiler *c, const char *code) {
    switch (*code) {
    case 'v': return &types[TY_VOID];
    case 'b': return &types[TY_BOOL];
    case 'i': return &types[TY_I32];
    case 'l': return &types[TY_I64];
    case 'u': return &types[TY_U64];
    case 's': return &types[TY_STRING];
    case 'p': return &types[TY_C_PTR];
    case 'a': return type_of(c,TY_ARRAY,&types[TY_STRING],NULL,0);
    case 'y': return type_of(c,TY_ARRAY,&types[TY_U8],NULL,0);
    case 'r': return type_of(c,TY_RESULT,abi_type(c,code+1),NULL,0);
    default: abort();
    }
}

typedef struct { const char *name, *native, *result, *params; } Native;
static const Native native_functions[] = {
#define ION_NATIVE(name, symbol, result, params) {name,#symbol,result,params},
#include "stdlib.def"
#undef ION_NATIVE
};

static void declare_ir(Compiler *c, const char *return_type, const char *name, const char *params) {
    const char *signature = format(c,"declare %s @%s(%s)\n",return_type,name,params);
    if (!strstr(contents(&c->declarations),signature)) append_ir(c,&c->declarations,signature);
}

static Operand invoke(Compiler *c, Type *type, const char *name, Operand *args, size_t count) {
    Ir operands = {0};
    for (size_t i = 0; i < count; ++i) {
        append_ir(c,&operands,format(c,"%s%s %s", i ? ", " : "", llvm_type(c,args[i].type),args[i].ir));
    }
    const char *call = format(c,"call %s %s%s(%s)",llvm_type(c,type),*name == '%' ? "" : "@",name,contents(&operands));
    if (type->kind == TY_VOID) { emit(c,call); return immediate(type,""); }
    return immediate(type,reg(c,call));
}

static Operand out_call(Compiler *c, Type *type, const char *name, Operand *args, size_t count) {
    const char *target = slot(c,type,0);
    Operand list[129];
    if (count > 128) abort();
    list[0] = immediate(&types[TY_STRING],target);
    if (count) memcpy(list + 1,args,count*sizeof *args);
    invoke(c,&types[TY_VOID],name,list,count+1);
    return load(c,type,target);
}

static Operand native_call(Compiler *c, const Native *f, const char *name, Operand *args, size_t count) {
    if (strlen(f->params) != count) syntax(c,format(c,"wrong number of arguments for %s",name));
    Type *r = abi_type(c,f->result);
    Ir params = {0};
    if (r->kind == TY_RESULT) append_ir(c,&params,"ptr");
    for (size_t i = 0; i < count; ++i) {
        Type *t = abi_type(c,f->params+i);
        args[i] = convert(c,args[i],t);
        append_ir(c,&params,format(c,"%s%s",params.len ? ", " : "",llvm_type(c,t)));
    }
    declare_ir(c,r->kind == TY_RESULT ? "void" : llvm_type(c,r),f->native,contents(&params));
    if (r->kind == TY_RESULT) return out_call(c,r,f->native,args,count);
    return invoke(c,r,f->native,args,count);
}

static int cell_type(Type *t) {
    if (t->kind == TY_STRING) return CELL_TEXT;
    if (floating(t)) return CELL_FLOAT;
    return unsigned_type(t) || t->kind == TY_BOOL ? CELL_UNSIGNED : CELL_SIGNED;
}

static Operand pack(Compiler *c, Operand v) {
    if (v.type->kind == TY_STRING)
        return immediate(&types[TY_U64],reg(c,format(c,"ptrtoint ptr %s to i64",v.ir)));
    if (floating(v.type)) return immediate(&types[TY_U64],
        reg(c,format(c,"bitcast double %s to i64",cast(c,v,&types[TY_F64]).ir)));
    return cast(c,v,&types[TY_U64]);
}

static Operand unpack_ir(Compiler *c, const char *cell, Type *t) {
    if (t->kind == TY_STRING) return immediate(t,reg(c,format(c,"inttoptr i64 %s to ptr",cell)));
    if (floating(t)) return cast(c,immediate(&types[TY_F64],reg(c,format(c,"bitcast i64 %s to double",cell))),t);
    return cast(c,immediate(&types[TY_U64],cell),t);
}

static Operand collection_new(Compiler *c, enum Kind kind, Type **generic, size_t ng, size_t n) {
    if (n || (kind == TY_MAP ? ng != 2 : ng > 1)) syntax(c,"invalid collection constructor");
    Type *key = kind == TY_MAP ? generic[0] : NULL;
    Type *value = ng ? generic[ng-1] : &types[TY_STRING];
    if (key && key->kind != TY_STRING && key->kind != TY_BOOL && !integer(key))
        syntax(c,"map key must be a string, integer or bool");
    if (value->kind < TY_BOOL || value->kind > TY_STRING) syntax(c,"invalid collection element type");
    Operand args[] = {
        immediate(&types[TY_I32],format(c,"%d",key ? cell_type(key) : 0)),
        immediate(&types[TY_I32],format(c,"%d",cell_type(value))),
    };
    return invoke(c,type_of(c,kind,value,key,0),"ion_collection_new",args,2);
}

static Operand collection_call(Compiler *c, enum Kind kind, const char *op, Operand *args, size_t n) {
    if (kind == TY_ARRAY && eq(op,"len") && n == 1 && args[0].type->kind == TY_FIXED)
        return immediate(&types[TY_U64],format(c,"%" PRIu64,args[0].type->count));
    if (args[0].type->kind != kind) syntax(c,"wrong collection type");
    Type *value = args[0].type->element;
    if (eq(op,"len") && n == 1) return invoke(c,&types[TY_U64],"ion_collection_len",args,n);
    if (eq(op,"clear") && n == 1) return invoke(c,&types[TY_VOID],"ion_collection_clear",args,n);
    if (kind == TY_ARRAY && eq(op,"join") && n == 2 && value->kind == TY_STRING) {
        args[1] = convert(c,args[1],&types[TY_STRING]);
        return invoke(c,&types[TY_STRING],"ion_array_join",args,n);
    }
    const char *native = NULL;
    int returns_value = 0;
    Type *status = type_of(c,TY_RESULT,&types[TY_VOID],NULL,0);
    if (kind == TY_MAP && n >= 2 && n <= 3) {
        args[1] = pack(c,convert(c,args[1],args[0].type->key));
        if (eq(op,"set") && n == 3) {
            args[2] = pack(c,convert(c,args[2],value));
            return invoke(c,&types[TY_VOID],"ion_map_set",args,n);
        }
        if (n == 2 && (eq(op,"has") || eq(op,"remove")))
            return invoke(c,&types[TY_BOOL],eq(op,"has") ? "ion_map_has" : "ion_map_remove",args,n);
        if (eq(op,"get") && n == 2) { native = "ion_map_get"; returns_value = 1; }
    } else if (kind != TY_MAP) {
        if (eq(op,"push") && n == 2) {
            args[1] = pack(c,convert(c,args[1],value));
            args[2] = immediate(&types[TY_I32],kind == TY_HEAP ? "1" : "0");
            return invoke(c,&types[TY_VOID],"ion_collection_push",args,3);
        }
        if (n == 1 && (eq(op,"pop") || (kind != TY_ARRAY && eq(op,"peek")))) {
            args[n++] = immediate(&types[TY_I32],kind == TY_HEAP ? "1" : "0");
            native = eq(op,"pop") ? "ion_collection_pop" : "ion_collection_peek";
            returns_value = 1;
        }
        if (kind == TY_ARRAY && (n == 2 || n == 3) && (eq(op,"get") || eq(op,"remove") ||
            eq(op,"set") || eq(op,"insert"))) {
            if ((eq(op,"set") || eq(op,"insert")) != (n == 3)) syntax(c,"wrong number of array arguments");
            args[1] = convert(c,args[1],&types[TY_U64]);
            native = format(c,"ion_collection_%s",op);
            if (n == 3) args[2] = pack(c,convert(c,args[2],value));
            else returns_value = 1;
        }
    }
    if (!native) syntax(c,format(c,"invalid collection operation: %s",op));
    if (!returns_value) return out_call(c,status,native,args,n);
    Type *raw_type = type_of(c,TY_RESULT,&types[TY_U64],NULL,0);
    Operand raw = out_call(c,raw_type,native,args,n);
    Type *expected = type_of(c,TY_RESULT,value,NULL,0);
    if (same(raw_type,expected)) return raw;
    Operand r = immediate(expected,"zeroinitializer");
    r = insert(c,r,immediate(&types[TY_STRING],extract(c,raw,0)),0);
    r = insert(c,r,immediate(&types[TY_STRING],extract(c,raw,1)),1);
    return insert(c,r,unpack_ir(c,extract(c,raw,2),value),2);
}

static Operand print_call(Compiler *c, const char *op, Operand *args, size_t n) {
    if (n != 1) syntax(c,"expected one print argument");
    Operand v = args[0];
    const char *native = NULL;
    if (v.type->kind == TY_STRING) native = "ion_print_text";
    else if (v.type->kind == TY_BOOL) native = "ion_print_bool";
    else if (floating(v.type)) {
        args[0] = cast(c,v,&types[TY_F64]);
        args[1] = immediate(&types[TY_I32],v.type->kind == TY_F32 ? "9" : "17");
        n = 2;
        native = "ion_print_f";
    } else if (integer(v.type)) {
        int u = unsigned_type(v.type);
        args[0] = cast(c,v,&types[u ? TY_U64 : TY_I64]);
        native = u ? "ion_print_u" : "ion_print_i";
    } else syntax(c,"print expects a string, bool or number");
    invoke(c,&types[TY_VOID],native,args,n);
    if (eq(op,"println")) invoke(c,&types[TY_VOID],"ion_newline",NULL,0);
    return immediate(&types[TY_VOID],"");
}

static Operand choose(Compiler *c, Operand a, Operand b, const char *pred) {
    const char *t = llvm_type(c,a.type);
    return immediate(a.type,reg(c,format(c,"select i1 %s, %s %s, %s %s",pred,t,a.ir,t,b.ir)));
}

static const char *compare_numeric(Compiler *c, Operand a, Operand b, const char *op) {
    int float_cmp = floating(a.type);
    const char *pred;
    if (eq(op,"==")) pred = float_cmp ? "oeq" : "eq";
    else if (eq(op,"!=")) pred = float_cmp ? "une" : "ne";
    else pred = format(c,"%c%s",float_cmp ? 'o' : unsigned_type(a.type) ? 'u' : 's',
        eq(op,"<") ? "lt" : eq(op,"<=") ? "le" : eq(op,">") ? "gt" : "ge");
    return reg(c,format(c,"%s %s %s %s, %s",float_cmp ? "fcmp" : "icmp",pred,llvm_type(c,a.type),a.ir,b.ir));
}

static Operand math_call(Compiler *c, const char *op, Operand *v, size_t n) {
    static const char *unary = "|sqrt|cbrt|exp|exp2|expm1|log|log2|log10|log1p|sin|cos|tan|asin|acos|atan|"
        "sinh|cosh|tanh|asinh|acosh|atanh|floor|ceil|trunc|round|erf|erfc|tgamma|lgamma|";
    static const char *binary = "|pow|hypot|atan2|fmod|remainder|copysign|fdim|nextafter|";
    static const char *checks = "|is_nan|is_inf|is_finite|sign_bit|";
    const char *needle = format(c,"|%s|",op);
    int check = strstr(checks,needle) != NULL;
    const char *constant = eq(op,"pi") ? "3.141592653589793" : eq(op,"tau") ? "6.283185307179586" :
        eq(op,"e") ? "2.718281828459045" : NULL;
    if (constant && !n) return immediate(&types[TY_F64],number_ir(c,constant,&types[TY_F64]));
    int arity = eq(op,"abs") || check || strstr(unary,needle) ? 1 :
        eq(op,"min") || eq(op,"max") || strstr(binary,needle) ? 2 :
        eq(op,"clamp") || eq(op,"fma") ? 3 : 0;
    if (!arity || n != (size_t)arity) syntax(c,format(c,"invalid std.math.%s call",op));
    Type *t = v[0].type;
    for (size_t i = 0; i < n; ++i) {
        if (!v[i].literal) { t = v[i].type; break; }
        if (floating(v[i].type)) t = v[i].type;
    }
    if (!integer(t) && !floating(t)) syntax(c,"math functions expect numeric arguments");
    for (size_t i = 0; i < n; ++i) v[i] = convert(c,v[i],t);
    if (eq(op,"min") || eq(op,"max") || eq(op,"clamp")) {
        const char *less = compare_numeric(c,v[0],v[1],"<");
        Operand selected = eq(op,"min") ? choose(c,v[0],v[1],less) : choose(c,v[1],v[0],less);
        if (n == 3) return choose(c,selected,v[2],compare_numeric(c,selected,v[2],"<"));
        return selected;
    }
    if (eq(op,"abs") && integer(t)) {
        if (unsigned_type(t)) return v[0];
        Operand zero = immediate(t,"0");
        Operand neg = immediate(t,reg(c,format(c,"sub %s 0, %s",llvm_type(c,t),v[0].ir)));
        return choose(c,neg,v[0],compare_numeric(c,v[0],zero,"<"));
    }
    if (!floating(t)) syntax(c,"math function expects float or double");
    if (check) {
        v[0] = cast(c,v[0],&types[TY_F64]);
        const char *native = format(c,"ion_math_%s",op);
        declare_ir(c,"i32",native,"double");
        return invoke(c,&types[TY_BOOL],native,v,n);
    }
    const char *native = format(c,"%s%s",eq(op,"abs") ? "fabs" : op,t->kind == TY_F32 ? "f" : "");
    const char *ir = llvm_type(c,t);
    const char *params = n == 1 ? ir : n == 2 ? format(c,"%s, %s",ir,ir) : format(c,"%s, %s, %s",ir,ir,ir);
    declare_ir(c,ir,native,params);
    return invoke(c,t,native,v,n);
}

static const Native *native_function(const char *name) {
    for (size_t i = 0; i < sizeof native_functions / sizeof *native_functions; ++i)
        if (eq(native_functions[i].name,name)) return &native_functions[i];
    return NULL;
}

static Operand standard_call(Compiler *c, const char *name, Type **generic, size_t ng, Operand *args, size_t n) {
    const char *op, *module = head(c,name+4,&op);
    enum Kind kind = eq(module,"array") ? TY_ARRAY : eq(module,"stack") ? TY_STACK :
        eq(module,"heap") ? TY_HEAP : eq(module,"map") ? TY_MAP : TY_VOID;
    if (kind != TY_VOID) {
        if (eq(op,"new")) return collection_new(c,kind,generic,ng,n);
        if (ng || !n) syntax(c,"invalid collection arguments");
        return collection_call(c,kind,op,args,n);
    }
    if (ng) syntax(c,"type arguments require a collection constructor");
    if (eq(module,"math")) return math_call(c,op,args,n);
    if (eq(module,"io") && (eq(op,"print") || eq(op,"println"))) return print_call(c,op,args,n);
    const Native *f = native_function(name+4);
    if (f) return native_call(c,f,name,args,n);
    syntax(c,format(c,"unknown standard function: %s",name));
}
