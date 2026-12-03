#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

typedef struct { size_t refs, len; unsigned char bytes[]; } Text;
typedef struct Pin { struct Pin *prev; Text *text; } Pin;
static Pin *pins;

static void *allocate(size_t n) {
    void *p = malloc(n);
    if (!p) abort();
    return p;
}

static void pin(Text *s) {
    if (!s || !s->refs) return; /* Literals have static storage. */
    Pin *p = allocate(sizeof *p);
    p->text = s;
    p->prev = pins;
    pins = p;
    ++s->refs;
}

static void release(Text *s) {
    if (s && s->refs && !--s->refs) free(s);
}

void *ion_mark(void) { return pins; }
void ion_reset(void *mark) {
    while (pins != mark) {
        Pin *p = pins;
        pins = p->prev;
        release(p->text);
        free(p);
    }
}

/* Each scalar starts with its string references, including result error fields. */
void ion_refs(void *cell, size_t count, size_t stride, size_t fields, int mode) {
    if (!cell) return;
    for (size_t i = 0; i < count; ++i) {
        for (size_t j = 0; j < fields; ++j) {
            Text *s;
            memcpy(&s, (char *)cell + i * stride + j * sizeof s, sizeof s);
            if (mode == 0) pin(s);
            else if (mode == 1) { if (s && s->refs) ++s->refs; }
            else release(s);
        }
    }
}

static Text *text(size_t n) {
    if (n > SIZE_MAX - sizeof(Text) - 1) abort();
    Text *s = allocate(sizeof(Text) + n + 1);
    s->refs = 1;
    s->len = n;
    s->bytes[n] = 0;
    pin(s);
    release(s);
    return s;
}

static Text *from(const char *p) {
    Text *s = text(strlen(p));
    memcpy(s->bytes, p, s->len);
    return s;
}

Text *ion_concat(Text *a, Text *b) {
    if (a->len > SIZE_MAX - b->len) abort();
    Text *s = text(a->len + b->len);
    memcpy(s->bytes, a->bytes, a->len);
    memcpy(s->bytes + a->len, b->bytes, b->len);
    return s;
}

int ion_compare(Text *a, Text *b) {
    int diff = memcmp(a->bytes, b->bytes, a->len < b->len ? a->len : b->len);
    return diff ? diff : (a->len > b->len) - (a->len < b->len);
}

uint64_t ion_len(Text *s) {
    size_t n = 0;
    for (size_t i = 0; i < s->len; ++i) n += (s->bytes[i] & 192) != 128;
    return n;
}

static int valid(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = p[i++];
        if (c < 128) continue;
        if (c < 194 || c > 244) return 0;
        size_t tail = c < 224 ? 1 : c < 240 ? 2 : 3;
        if (n - i < tail) return 0;
        if ((c == 224 && p[i] < 160) || (c == 237 && p[i] >= 160) ||
            (c == 240 && p[i] < 144) || (c == 244 && p[i] >= 144)) return 0;
        while (tail--) if ((p[i++] & 192) != 128) return 0;
    }
    return 1;
}

static void console(void) {
#ifdef _WIN32
    static int initialized;
    if (!initialized) {
        initialized = 1;
        if (_isatty(_fileno(stdout))) SetConsoleOutputCP(CP_UTF8);
        if (_isatty(_fileno(stdin))) SetConsoleCP(CP_UTF8);
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
    }
#endif
}

void ion_print_text(Text *s) { console(); fwrite(s->bytes, 1, s->len, stdout); }
void ion_print_bool(int x) { console(); fputs(x ? "true" : "false", stdout); }
void ion_print_i(int64_t x) { console(); printf("%" PRId64, x); }
void ion_print_u(uint64_t x) { console(); printf("%" PRIu64, x); }
void ion_print_f(double x, int digits) { console(); printf("%.*g", digits, x); }
void ion_newline(void) { console(); putchar('\n'); }

typedef struct { Text *code, *message, *value; } Read;
typedef struct { Text *code, *message; } Status;

static void failure(Status *s, const char *code, const char *message) {
    s->code = from(code);
    s->message = from(message);
}

static FILE *open_file(Text *path, int writing) {
    if (memchr(path->bytes, 0, path->len)) { errno = EINVAL; return NULL; }
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, NULL, 0);
    if (!n) { errno = EINVAL; return NULL; }
    wchar_t *wide = allocate(sizeof(*wide) * (size_t)n);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, wide, n);
    FILE *f = _wfopen(wide, writing ? L"wb" : L"rb");
    free(wide);
    return f;
#else
    return fopen((char *)path->bytes, writing ? "wb" : "rb");
#endif
}

void ion_read(Read *out, Text *path) {
    FILE *f;
    if (path) f = open_file(path, 0);
    else { console(); fflush(stdout); f = stdin; }
    size_t n = 0, cap = 0;
    unsigned char *buf = NULL;
    int c = EOF;
    Status status = {0};
    if (!f) failure(&status, errno == ENOENT ? "not_found" : "io", "Cannot open file");
    else {
        while ((c = fgetc(f)) != EOF && (path || c != '\n')) {
            if (n == cap) {
                if (cap > SIZE_MAX / 2) abort();
                cap = cap ? cap * 2 : 256;
                buf = realloc(buf, cap);
                if (!buf) abort();
            }
            buf[n++] = (unsigned char)c;
        }
        if (ferror(f)) failure(&status, "io", "Read failed");
        else if (!path && c == EOF && !n) failure(&status, "eof", "End of input");
        else if (!valid(buf, n)) failure(&status, "invalid_utf8", "Invalid UTF-8");
        if (path && fclose(f) && !status.code) failure(&status, "io", "Close failed");
    }
    out->code = status.code;
    out->message = status.message;
    out->value = NULL;
    if (!status.code) {
        if (!path && c == '\n' && n && buf[n-1] == '\r') --n;
        out->value = text(n);
        if (n) memcpy(out->value->bytes, buf, n);
    }
    free(buf);
}

void ion_write(Status *out, Text *path, Text *s) {
    *out = (Status){0};
    FILE *f = open_file(path, 1);
    if (!f) { failure(out, "io", "Cannot open file for writing"); return; }
    int failed = fwrite(s->bytes, 1, s->len, f) != s->len;
    if (fclose(f) || failed) failure(out, "io", "Write failed");
}
