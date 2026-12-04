#include <errno.h>
#include <math.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <direct.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <pthread.h>
#include <dirent.h>
#include <sys/utsname.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#include <unistd.h>
#include <sys/wait.h>
extern char **environ;
#endif

typedef struct { _Atomic size_t refs; size_t len; } Header;
typedef struct { Header header; unsigned char bytes[]; } Text;
typedef struct { Header header; void (*drop)(void *); } Object;
/* SIZE_MAX identifies a reference-counted collection. */
enum { CELL_SIGNED = 1, CELL_UNSIGNED, CELL_FLOAT, CELL_TEXT };
typedef struct {
    Header header;
    size_t count, capacity;
    uint64_t *items;
    int key, value;
} Collection;
typedef Collection Strings;

typedef struct Pin { struct Pin *prev; Header *text; } Pin;
static _Thread_local Pin *pins;

static void *allocate(size_t n) {
    void *p = malloc(n);
    if (!p) abort();
    return p;
}

static void pin(void *ptr) {
    Header *s = ptr;
    if (!s || !s->refs) return; /* Literals have static storage. */
    Pin *p = allocate(sizeof *p);
    p->text = s;
    p->prev = pins;
    pins = p;
    ++s->refs;
}

static void clear(Collection *c);

static void release(void *ptr) {
    Header *s = ptr;
    if (!s || !s->refs || --s->refs) return;
    if (s->len == SIZE_MAX) {
        Collection *c = (Collection *)s;
        clear(c);
        free(c->items);
    } else if (s->len == SIZE_MAX - 1) {
        Object *object = ptr;
        object->drop(object);
    }
    free(s);
}

void *ion_object_new(size_t size, void (*drop)(void *)) {
    Object *object = calloc(1,size);
    if (!object) abort();
    *object = (Object){.header = {1, SIZE_MAX - 1}, .drop = drop};
    pin(object);
    release(object);
    return object;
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
            Header *s;
            memcpy(&s, (char *)cell + i * stride + j * sizeof s, sizeof s);
            if (mode == 0) pin(s);
            else if (mode == 1) { if (s && s->refs) ++s->refs; }
            else release(s);
        }
    }
}

typedef struct { Text *code, *message, *value; } Read;
typedef struct { Text *code, *message; } Status;

#include "tasks.inc"
#include "strings.inc"
#include "collections.inc"
#include "process.inc"
#include "tempfiles.inc"
#include "io.inc"
#include "paths.inc"
#include "system.inc"
#include "filesystem.inc"

int ion_math_is_nan(double x) { return isnan(x) != 0; }
int ion_math_is_inf(double x) { return isinf(x) != 0; }
int ion_math_is_finite(double x) { return isfinite(x) != 0; }
int ion_math_sign_bit(double x) { return signbit(x) != 0; }

#include "../compiler/compile.inc"
