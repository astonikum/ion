/* Included by runtime.c so the frontend and generated programs share the text ABI. */
#include <setjmp.h>
#include <stdarg.h>

typedef struct Memory { struct Memory *next; } Memory;
typedef struct { char *data; size_t len, cap; } Ir;
typedef struct { const char *word; unsigned line, column; } Token;
typedef struct Module Module;
typedef struct Package Package;
typedef struct Type Type;
typedef struct Function Function;
typedef struct Nominal Nominal;
typedef struct Member Member;

enum Kind { TY_VOID, TY_BOOL, TY_I8, TY_I16, TY_I32, TY_I64, TY_U8, TY_U16, TY_U32, TY_U64, TY_F32, TY_F64,
            TY_STRING, TY_RESULT, TY_ERROR_VALUE, TY_FIXED, TY_ARRAY, TY_STACK, TY_HEAP, TY_MAP, TY_CLASS, TY_STRUCT, TY_ENUM, TY_TASK, TY_C_PTR, TY_FN };
struct Type { enum Kind kind; Type *element, *key; uint64_t count; Nominal *nominal; Type **parameters; };
static Type types[] = {
    [TY_VOID] = {.kind = TY_VOID}, [TY_BOOL] = {.kind = TY_BOOL},
    [TY_I8] = {.kind = TY_I8}, [TY_I16] = {.kind = TY_I16},
    [TY_I32] = {.kind = TY_I32}, [TY_I64] = {.kind = TY_I64},
    [TY_U8] = {.kind = TY_U8}, [TY_U16] = {.kind = TY_U16},
    [TY_U32] = {.kind = TY_U32}, [TY_U64] = {.kind = TY_U64},
    [TY_F32] = {.kind = TY_F32}, [TY_F64] = {.kind = TY_F64},
    [TY_STRING] = {.kind = TY_STRING}, [TY_ERROR_VALUE] = {.kind = TY_ERROR_VALUE},
    [TY_C_PTR] = {.kind = TY_C_PTR},
};

typedef struct { const char *name; Type *type; int mutable, moved; } Parameter;
struct Member {
    Member *next;
    const char *name;
    Type *type;
    unsigned index;
    int64_t value;
    int public;
};
struct Nominal {
    Nominal *next, *base;
    Module *module;
    const char *name, *layout, *vtable;
    Type type;
    Member *members;
    Function *methods, *constructors;
    size_t start;
    unsigned fields, virtuals, state;
    int public;
};
struct Function {
    Function *next, *foreign_next;
    Module *module;
    const char *name, *symbol;
    Type *type;
    Parameter *params;
    size_t count, body;
    Nominal *owner;
    unsigned dispatch;
    int public, constructor, is_static, override, foreign, infer_return;
};
typedef struct Binding {
    struct Binding *next;
    const char *name, *path;
    size_t position;
    int kind, public;
    Module *module;
} Binding;
struct Module {
    Module *next;
    Package *package;
    Text *path;
    Token *tokens;
    size_t count;
    unsigned id;
    int active;
    Binding *bindings;
    Function *functions;
    Nominal *types;
};
typedef struct Dependency {
    struct Dependency *next;
    const char *alias;
    Package *package;
} Dependency;
struct Package {
    Package *next, *link_next;
    Text *manifest, *entry;
    const char *name;
    Module *root;
    Dependency *dependencies;
    Strings *c_inputs, *c_link;
    int active;
};
typedef struct Local {
    struct Local *next, *allocated;
    const char *name, *slot, *init_slot;
    Type *type;
    unsigned depth;
    int mutable, initialized;
} Local;
typedef struct Capture {
    struct Capture *next;
    Local *local;
    unsigned index;
} Capture;
typedef struct CaptureScope {
    struct CaptureScope *parent;
    Local *outer;
    Capture *first, **last;
    const char *layout;
    Ir setup;
    unsigned count, closure;
} CaptureScope;
typedef struct Control {
    struct Control *outer;
    const char *stop, *next;
    int broke;
} Control;
typedef struct {
    Memory *memory;
    Ir output, globals, declarations, task_types, workers, body, slots;
    Module *modules, *module;
    Package *packages, *link_packages;
    Token *tokens;
    size_t pos, token_count;
    const char *file;
    char diagnostic[2048];
    jmp_buf failed;
    Function *fn, *foreign_functions;
    Local *locals, *allocated;
    Control *control;
    CaptureScope *capture;
    unsigned module_id, serial, global_id, depth, expression_depth, statement_depth;
    int terminated;
} Compiler;
typedef struct {
    Type *type;
    const char *ir, *literal, *address;
    Local *local;
    int moved, member, called;
} Operand;

static void *arena(Compiler *c, size_t size) {
    if (size > SIZE_MAX - sizeof(Memory)) abort();
    Memory *m = allocate(sizeof *m + size);
    m->next = c->memory;
    c->memory = m;
    memset(m + 1, 0, size);
    return m + 1;
}

static char *spread(Compiler *c, const char *s, size_t n) {
    char *t = arena(c, n + 1);
    memcpy(t, s, n);
    return t;
}

static char *format(Compiler *c, const char *fmt, ...) {
    va_list ap, copy;
    va_start(ap, fmt);
    va_copy(copy, ap);
    int n = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (n < 0) abort();
    char *s = arena(c, (size_t)n + 1);
    vsnprintf(s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return s;
}

static void append_ir(Compiler *c, Ir *out, const char *s) {
    size_t n = strlen(s);
    if (n >= SIZE_MAX - out->len) abort();
    size_t required = out->len + n + 1;
    if (required > out->cap) {
        size_t cap = out->cap ? out->cap : 256;
        while (cap < required) {
            if (cap > SIZE_MAX / 2) abort();
            cap *= 2;
        }
        char *data = arena(c, cap);
        if (out->data) memcpy(data, out->data, out->len);
        out->data = data;
        out->cap = cap;
    }
    memcpy(out->data + out->len, s, n + 1);
    out->len += n;
}

static const char *contents(Ir *b) { return b->data ? b->data : ""; }
static int eq(const char *a, const char *b) { return strcmp(a, b) == 0; }

static _Noreturn void syntax(Compiler *c, const char *message) {
    Token t = c->tokens ? c->tokens[c->pos <= c->token_count ? c->pos : c->token_count] : (Token){0};
    if (t.line) {
        int n = snprintf(c->diagnostic, sizeof c->diagnostic, "%s:%u:%u: error: %s",
                         c->file, t.line, t.column, message);
        if (n >= 0 && (size_t)n < sizeof c->diagnostic && t.column <= 160) {
            Read source;
            ion_read(&source,from(c->file));
            if (source.value) {
                const char *line = (const char *)source.value->bytes;
                for (unsigned i = 1; i < t.line && line; ++i) {
                    line = strchr(line,'\n');
                    if (line) ++line;
                }
                if (line) {
                    size_t length = strcspn(line,"\r\n");
                    if (length <= 160) snprintf(c->diagnostic + n,sizeof c->diagnostic - (size_t)n,
                        "\n %5u | %.*s\n       | %*s^",t.line,(int)length,line,(int)t.column - 1,"");
                }
            }
        }
    } else snprintf(c->diagnostic, sizeof c->diagnostic, "%s: error: %s", c->file, message);
    longjmp(c->failed, 1);
}

static int letter(int ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

static int digit(int ch) { return ch >= '0' && ch <= '9'; }

static size_t trivia_size(const unsigned char *s, size_t n) {
    if (!n) return 0;
    if ((s[0] >= 9 && s[0] <= 13) || (s[0] >= 28 && s[0] <= 32)) return 1;
    if (n >= 2 && s[0] == 0xc2 && (s[1] == 0x85 || s[1] == 0xa0)) return 2;
    if (n >= 3 && ((s[0] == 0xe1 && s[1] == 0x9a && s[2] == 0x80) ||
        (s[0] == 0xe2 && ((s[1] == 0x80 && ((s[2] >= 0x80 && s[2] <= 0x8a) ||
        s[2] == 0xa8 || s[2] == 0xa9 || s[2] == 0xaf)) || (s[1] == 0x81 && s[2] == 0x9f))) ||
        (s[0] == 0xe3 && s[1] == 0x80 && s[2] == 0x80))) return 3;
    return 0;
}

static Token *tokenize(Compiler *c, Text *source, size_t *count) {
    const unsigned char *s = source->bytes;
    size_t n = source->header.len, i = 0, used = 0, cap = 256;
    Token *tokens = arena(c, cap * sizeof *tokens);
    unsigned line = 1, column = 1;
    if (n >= 3 && !memcmp(s, "\xef\xbb\xbf", 3)) i = 3;
    while (i < n) {
        size_t first = i;
        unsigned l = line, col = column;
        int skip = 0;
        size_t space = trivia_size(s + i, n - i);
        if (space) { i += space; skip = 1; }
        else if (s[i] == '/' && s[i + 1] == '/') {
            while (i < n && s[i] != '\n') ++i;
            skip = 1;
        } else if (s[i] == '/' && s[i + 1] == '*') {
            i += 2;
            while (i < n && !(s[i] == '*' && s[i + 1] == '/')) ++i;
            if (i < n) { i += 2; skip = 1; }
        } else if (letter(s[i])) {
            do { ++i; } while (letter(s[i]) || digit(s[i]));
        } else if (digit(s[i])) {
            do { ++i; } while (digit(s[i]));
            if (s[i] == '.' && digit(s[i + 1])) {
                ++i;
                while (digit(s[i])) ++i;
            }
            if (s[i] == 'e' || s[i] == 'E') {
                size_t exponent = i + 1;
                if (s[exponent] == '+' || s[exponent] == '-') ++exponent;
                if (digit(s[exponent])) {
                    i = exponent + 1;
                    while (digit(s[i])) ++i;
                }
            }
            if (letter(s[i])) {
                do { ++i; } while (letter(s[i]) || digit(s[i]));
            }
        } else if (s[i] == '"') {
            ++i;
            while (i < n && s[i] != '\n' && s[i] != '\r') {
                if (s[i++] == '"') break;
                if (s[i - 1] == '\\' && i < n && s[i] != '\n' && s[i] != '\r') ++i;
            }
        } else {
            ++i;
            if ((s[i] == '=' && strchr("+-=<>!", s[first])) ||
                (s[i] == s[first] && strchr(".+-&|", s[first])) ||
                (s[first] == '-' && s[i] == '>')) ++i;
        }
        for (size_t at = first; at < i; ++at) {
            if (s[at] == '\n') { ++line; column = 1; }
            else ++column;
        }
        if (skip) continue;
        if (used + 1 == cap) {
            if (cap > SIZE_MAX / sizeof *tokens / 2) abort();
            Token *expanded = arena(c, cap * 2 * sizeof *tokens);
            memcpy(expanded, tokens, used * sizeof *tokens);
            tokens = expanded;
            cap *= 2;
        }
        tokens[used++] = (Token){spread(c, (const char *)s + first, i - first), l, col};
    }
    tokens[used] = (Token){"", line, column};
    *count = used;
    return tokens;
}

static const char *word(Compiler *c) { return c->pos <= c->token_count ? c->tokens[c->pos].word : ""; }
static int at(Compiler *c, const char *s) { return eq(word(c), s); }
static int take(Compiler *c, const char *s) {
    if (!at(c, s)) return 0;
    ++c->pos;
    return 1;
}
static void need(Compiler *c, const char *s) {
    if (!take(c, s)) syntax(c, format(c, "expected %s, found %s", s, *word(c) ? word(c) : "end of file"));
}

static const char *identifier(Compiler *c) {
    if (!letter((unsigned char)*word(c))) syntax(c, "expected an identifier");
    return c->tokens[c->pos++].word;
}

static const char *qualified(Compiler *c) {
    const char *id = identifier(c);
    while (take(c, ".")) id = format(c, "%s.%s", id, identifier(c));
    return id;
}

static void finish(Compiler *c) {
    if (take(c, ";") || at(c, "}") || at(c, "") ||
        (c->pos && c->tokens[c->pos].line > c->tokens[c->pos - 1].line)) return;
    syntax(c, "expected ; or newline");
}

static const char *binding_name(const char *s) {
    const char *dot = strrchr(s, '.');
    return dot ? dot + 1 : s;
}

static unsigned unit16(Compiler *c, const char **s, const char *end) {
    unsigned code = 0;
    for (int i = 0; i < 4; ++i) {
        if (*s == end) syntax(c, "incomplete Unicode escape");
        unsigned char ch = *(*s)++;
        if (ch >= '0' && ch <= '9') code = (code << 4) + ch - '0';
        else if ((ch | 32) >= 'a' && (ch | 32) <= 'f') code = (code << 4) + (ch | 32) - 'a' + 10;
        else syntax(c, "invalid Unicode escape");
    }
    return code;
}

static Text *decode(Compiler *c, const char *s) {
    size_t length = strlen(s);
    if (length < 2 || s[0] != '"' || s[length - 1] != '"') syntax(c, "unterminated string");
    const char *end = s + length - 1;
    Text *value = text(length);
    size_t n = 0;
    for (++s; s < end;) {
        unsigned char ch = *s++;
        if (ch < 32) syntax(c, "invalid control character in string");
        if (ch != '\\') { value->bytes[n++] = ch; continue; }
        if (s == end) syntax(c, "incomplete escape");
        ch = *s++;
        const char *escapes = "\"\\/bfnrt";
        const char *match = strchr(escapes, ch);
        if (match) { value->bytes[n++] = "\"\\/\b\f\n\r\t"[match - escapes]; continue; }
        if (ch != 'u') syntax(c, "invalid escape");
        unsigned code = unit16(c, &s, end);
        if (code >= 0xd800 && code <= 0xdbff) {
            if (end - s < 2 || s[0] != '\\' || s[1] != 'u') syntax(c, "expected low surrogate");
            s += 2;
            unsigned low = unit16(c, &s, end);
            if (low < 0xdc00 || low > 0xdfff) syntax(c, "invalid low surrogate");
            code = 0x10000 + ((code - 0xd800) << 10) + low - 0xdc00;
        } else if (code >= 0xdc00 && code <= 0xdfff) syntax(c, "unpaired low surrogate");
        if (code < 0x80) value->bytes[n++] = (unsigned char)code;
        else if (code < 0x800) {
            value->bytes[n++] = 0xc0 | (code >> 6);
            value->bytes[n++] = 0x80 | (code & 63);
        } else {
            if (code >= 0x10000) {
                value->bytes[n++] = 0xf0 | (code >> 18);
                value->bytes[n++] = 0x80 | ((code >> 12) & 63);
            } else value->bytes[n++] = 0xe0 | (code >> 12);
            value->bytes[n++] = 0x80 | ((code >> 6) & 63);
            value->bytes[n++] = 0x80 | (code & 63);
        }
    }
    value->header.len = n;
    value->bytes[n] = 0;
    return value;
}

static const char *type_names[] = {"void","bool","i8","i16","i32","i64","u8","u16","u32","u64",
    "f32","f64","string","result","error","fixed","arrays","stacks","heaps","maps",
    [TY_TASK] = "task", [TY_C_PTR] = "c_ptr", [TY_FN] = "fn"};
static const char *type_aliases[] = {"byte","short","int","long","ubyte","ushort","uint","ulong","float","double"};

static int scalar_kind(const char *name) {
    if (eq(name, "c_ptr")) return TY_C_PTR;
    for (int i = TY_VOID; i <= TY_STRING; ++i) if (eq(type_names[i], name)) return i;
    for (int i = TY_I8; i <= TY_F64; ++i) if (eq(type_aliases[i - TY_I8], name)) return i;
    return -1;
}

static Type *type_of(Compiler *c, enum Kind kind, Type *element, Type *key, uint64_t count) {
    Type *t = arena(c, sizeof *t);
    *t = (Type){.kind = kind, .element = element, .key = key, .count = count};
    return t;
}

static Type *function_type(Compiler *c, Type *result, Type **parameters, size_t count) {
    Type *type = type_of(c,TY_FN,result,NULL,count);
    if (count) {
        type->parameters = arena(c,count * sizeof *parameters);
        memcpy(type->parameters,parameters,count * sizeof *parameters);
    }
    return type;
}

static int same(Type *a, Type *b) {
    if (a == b) return 1;
    if (!a || !b || a->kind != b->kind || a->nominal != b->nominal || a->count != b->count) return 0;
    if (a->kind == TY_FN)
        for (size_t i = 0; i < a->count; ++i)
            if (!same(a->parameters[i],b->parameters[i])) return 0;
    return same(a->element, b->element) && same(a->key, b->key);
}

static const char *type_name(Type *t) {
    return t->nominal ? t->nominal->name : type_names[t->kind];
}

static int inheritance_distance(Nominal *child, Nominal *base) {
    int distance = 0;
    for (; child; child = child->base, ++distance) if (child == base) return distance;
    return -1;
}

static int integer(Type *t) { return t->kind >= TY_I8 && t->kind <= TY_U64; }
static int floating(Type *t) { return t->kind == TY_F32 || t->kind == TY_F64; }
static int unsigned_type(Type *t) { return t->kind >= TY_U8 && t->kind <= TY_U64; }
static int bits(Type *t) { return t->kind == TY_BOOL ? 32 : 8 << ((t->kind - TY_I8) % 4); }
static int collection_type(Type *t) { return t->kind >= TY_ARRAY && t->kind <= TY_MAP; }

static const char *llvm_type(Compiler *c, Type *t) {
    if (integer(t) || t->kind == TY_BOOL) return format(c, "i%d", bits(t));
    if (t->kind == TY_VOID) return "void";
    if (t->kind == TY_ENUM) return "i32";
    if (t->kind == TY_CLASS || t->kind == TY_TASK || t->kind == TY_C_PTR || t->kind == TY_FN) return "ptr";
    if (t->kind == TY_STRUCT) return t->nominal->layout;
    if (t->kind == TY_STRING || collection_type(t)) return "ptr";
    if (t->kind == TY_F32) return "float";
    if (t->kind == TY_F64) return "double";
    if (t->kind == TY_FIXED) return format(c, "[%" PRIu64 " x %s]", t->count, llvm_type(c,t->element));
    if (t->kind == TY_ERROR_VALUE || t->element->kind == TY_VOID) return "{ptr, ptr}";
    return format(c, "{ptr, ptr, %s}", llvm_type(c, t->element));
}

static Type *fixed_length(Compiler *c, Type *element) {
    const char *raw = word(c);
    char *end;
    if (!digit((unsigned char)*raw)) syntax(c, "expected fixed array length");
    uint64_t length = strtoull(raw, &end, 10);
    if (*end || length > INT32_MAX) syntax(c, "expected fixed array length");
    ++c->pos;
    need(c, "]");
    if (element->kind == TY_VOID || element->kind == TY_FIXED || element->kind == TY_RESULT)
        syntax(c, "invalid fixed array element type");
    return type_of(c, TY_FIXED, element, NULL, length);
}

static Nominal *resolve_type(Compiler *c, Module *m, const char *name, int external, unsigned depth);

static Type *parse_type(Compiler *c, unsigned depth, int allow_result) {
    if (depth > 64) syntax(c, "type nesting exceeds 64 levels");
    size_t start = c->pos;
    const char *name = qualified(c);
    int kind = scalar_kind(name);
    Type *t;
    if (kind >= 0) t = &types[kind];
    else if (eq(name, "strings")) t = type_of(c, TY_ARRAY, &types[TY_STRING], NULL, 0);
    else if (eq(name,"fn")) {
        need(c,"<");
        Type *result = parse_type(c,depth + 1,1);
        Type *parameters[128];
        size_t count = 0;
        while (take(c,",")) {
            if (count == sizeof parameters / sizeof *parameters) syntax(c,"too many function parameters");
            Type *parameter = parse_type(c,depth + 1,0);
            if (parameter->kind == TY_VOID) syntax(c,"parameter cannot have type void");
            parameters[count++] = parameter;
        }
        need(c,">");
        t = function_type(c,result,parameters,count);
    } else {
        kind = eq(name, "result") ? TY_RESULT : eq(name, "task") && at(c,"<") ? TY_TASK : -1;
        for (int i = TY_ARRAY; i <= TY_MAP; ++i) if (eq(name, type_names[i])) kind = i;
        if (kind < 0) {
            Nominal *named = resolve_type(c,c->module,name,0,0);
            if (!named) {
                c->pos = start;
                syntax(c, format(c, "unknown type %s", name));
            }
            t = &named->type;
            return take(c,"[") ? fixed_length(c,t) : t;
        }
        if (kind == TY_RESULT && !allow_result)
            syntax(c, "result<T> is only allowed as a return type");
        need(c, "<");
        Type *key = NULL, *value = parse_type(c, depth + 1, kind == TY_TASK);
        if (kind == TY_MAP) {
            key = value;
            need(c, ",");
            value = parse_type(c, depth + 1, 0);
            if (key->kind != TY_STRING && key->kind != TY_BOOL && !integer(key))
                syntax(c, "map key must be a string, integer or bool");
        }
        need(c, ">");
        if ((kind == TY_RESULT && value->kind == TY_FIXED) ||
            (kind != TY_RESULT && kind != TY_TASK && (value->kind < TY_BOOL || value->kind > TY_STRING)))
            syntax(c, "invalid generic type argument");
        t = type_of(c, kind, value, key, 0);
    }
    return take(c, "[") ? fixed_length(c, t) : t;
}
