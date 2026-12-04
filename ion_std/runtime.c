#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>
#include <sys/wait.h>
extern char **environ;
#endif

typedef struct { size_t refs, len; } Header;
typedef struct { Header header; unsigned char bytes[]; } Text;
/* SIZE_MAX cannot be a text length. Lists share the reference-counted header. */
typedef struct { Header header; size_t count, capacity; Text **items; } Strings;

typedef struct Pin { struct Pin *prev; Header *text; } Pin;
static Pin *pins;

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

static void release(void *ptr) {
    Header *s = ptr;
    if (!s || !s->refs || --s->refs) return;
    if (s->len == SIZE_MAX) {
        Strings *list = (Strings *)s;
        for (size_t i = 0; i < list->count; ++i) release(list->items[i]);
        free(list->items);
    }
    free(s);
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

#include "strings.inc"
#include "lists.inc"
#include "process.inc"
#include "tempfiles.inc"
#include "io.inc"
#include "paths.inc"
