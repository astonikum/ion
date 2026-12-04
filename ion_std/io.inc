static void console(void) {
#ifdef _WIN32
    lock_tasks();
    static int initialized;
    if (!initialized) {
        initialized = 1;
        if (_isatty(_fileno(stdout)) || _isatty(_fileno(stderr))) SetConsoleOutputCP(CP_UTF8);
        if (_isatty(_fileno(stdin))) SetConsoleCP(CP_UTF8);
        _setmode(_fileno(stdin), _O_BINARY);
        _setmode(_fileno(stdout), _O_BINARY);
        _setmode(_fileno(stderr), _O_BINARY);
    }
    unlock_tasks();
#endif
}

void ion_print_text(Text *s) { console(); fwrite(s->bytes, 1, s->header.len, stdout); }
void ion_print_bool(int x) { console(); fputs(x ? "true" : "false", stdout); }
void ion_print_i(int64_t x) { console(); printf("%" PRId64, x); }
void ion_print_u(uint64_t x) { console(); printf("%" PRIu64, x); }
void ion_print_f(double x, int digits) { console(); printf("%.*g", digits, x); }
void ion_newline(void) { console(); putchar('\n'); }

static void failure(Status *s, const char *code, const char *message) {
    s->code = from(code);
    s->message = from(message);
}

static FILE *open_file(Text *path, int writing) {
    if (memchr(path->bytes, 0, path->header.len)) { errno = EINVAL; return NULL; }
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, NULL, 0);
    if (!n) { errno = EINVAL; return NULL; }
    wchar_t *wide = allocate(sizeof(*wide) * (size_t)n);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, wide, n);
    FILE *f = _wfopen(wide, writing == 2 ? L"ab" : writing ? L"wb" : L"rb");
    free(wide);
    return f;
#else
    return fopen((char *)path->bytes, writing == 2 ? "ab" : writing ? "wb" : "rb");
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
#ifdef _WIN32
        if (!path) AcquireSRWLockExclusive(&stdin_lock);
#endif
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
#ifdef _WIN32
        if (!path) ReleaseSRWLockExclusive(&stdin_lock);
#endif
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

static void write_file(Status *out, Text *path, Text *s, int append) {
    *out = (Status){0};
    FILE *f = open_file(path, append ? 2 : 1);
    if (!f) { failure(out, "io", "Cannot open file for writing"); return; }
    int failed = fwrite(s->bytes, 1, s->header.len, f) != s->header.len;
    if (fclose(f) || failed) failure(out, "io", "Write failed");
}

void ion_write(Status *out, Text *path, Text *s) { write_file(out, path, s, 0); }
void ion_append(Status *out, Text *path, Text *s) { write_file(out, path, s, 1); }

void ion_read_line(Read *out) { ion_read(out, NULL); }
