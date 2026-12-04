#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

typedef struct Text Text;
typedef struct { Text *code, *message, *value; } Read;
Text *ion_from_bytes(const char *, size_t);
const char *ion_bytes(Text *);
uint64_t ion_byte_len(Text *);
void ion_compile_llvm(Read *, Text *, int32_t);
void ion_init_args(int, char **);
void *ion_mark(void);
void ion_reset(void *);

int main(int argc, char **argv) {
    if (argc != 2) {
        fputs("usage: ion-seed SOURCE\n", stderr);
        return 2;
    }
    void *mark = ion_mark();
    ion_init_args(argc, argv);
    Read result;
    /* Use the runtime to decode Windows command-line arguments as UTF-8. */
#ifdef _WIN32
    typedef struct Strings Strings;
    Strings *ion_args(void);
    void ion_args_get(Read *, Strings *, uint64_t);
    Read arg;
    ion_args_get(&arg, ion_args(), 1);
    ion_compile_llvm(&result, arg.value, 1);
    _setmode(_fileno(stdout), _O_BINARY);
#else
    ion_compile_llvm(&result, ion_from_bytes(argv[1], strlen(argv[1])), 1);
#endif
    int status;
    if (result.code) {
        fprintf(stderr, "%s\n", ion_bytes(result.message));
        status = 1;
    } else {
        size_t length = (size_t)ion_byte_len(result.value);
        status = fwrite(ion_bytes(result.value), 1, length, stdout) != length || fflush(stdout) == EOF;
    }
    ion_reset(mark);
    return status;
}
