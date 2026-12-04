int ion_windows(void) {
#ifdef _WIN32
    return 1;
#else
    return 0;
#endif
}

static int arg_count;
static char **arg_values;
void ion_init_args(int argc, char **argv) {
    arg_count = argc;
    arg_values = argv;
}

Strings *ion_args(void) {
    Strings *args = ion_args_new();
#ifdef _WIN32
    int count;
    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide) abort();
    for (int i = 0; i < count; ++i) {
        int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, NULL, 0, NULL, NULL);
        if (!n) abort();
        Text *arg = text((size_t)n - 1);
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide[i], -1, (char *)arg->bytes, n, NULL, NULL);
        ion_args_push(args, arg);
    }
    LocalFree(wide);
#else
    for (int i = 0; i < arg_count; ++i) {
        size_t n = strlen(arg_values[i]);
        if (!valid((unsigned char *)arg_values[i], n)) abort();
        ion_args_push(args, from(arg_values[i]));
    }
#endif
    return args;
}

typedef struct { Text *code, *message; int32_t value; } ExitStatus;

#ifdef _WIN32
static SRWLOCK stdin_lock = SRWLOCK_INIT;

/* The Microsoft CRT splits a single command line, including quoted empty arguments. */
static wchar_t *quote_arg(const wchar_t *raw) {
    size_t n = wcslen(raw);
    if (n > (SIZE_MAX / sizeof(wchar_t) - 3) / 2) abort();
    wchar_t *quoted = allocate((2 * n + 3) * sizeof *quoted);
    wchar_t *p = quoted;
    *p++ = L'"';
    size_t slashes = 0;
    for (; *raw; ++raw) {
        if (*raw == L'\\') { ++slashes; continue; }
        size_t count = *raw == L'"' ? 2 * slashes + 1 : slashes;
        while (count--) *p++ = L'\\';
        slashes = 0;
        *p++ = *raw;
    }
    for (size_t j = 0; j < slashes * 2; ++j) *p++ = L'\\';
    *p++ = L'"';
    *p = 0;
    return quoted;
}
#endif

static FILE *open_file(Text *path, int writing);

static void run(ExitStatus *out, Strings *args, Text *input) {
    *out = (ExitStatus){0};
    if (!args->count || !as_text(args->items[0])->header.len) goto failed;
    if (input && memchr(input->bytes, 0, input->header.len)) goto failed;
    char **argv = allocate((args->count + 1) * sizeof *argv);
    for (size_t i = 0; i < args->count; ++i) {
        Text *arg = as_text(args->items[i]);
        if (memchr(arg->bytes, 0, arg->header.len)) { free(argv); goto failed; }
        argv[i] = (char *)arg->bytes;
    }
    argv[args->count] = NULL;
    fflush(stdout);
#ifdef _WIN32
    wchar_t **wide = allocate((args->count + 1) * sizeof *wide);
    wchar_t *program = NULL;
    size_t i = 0;
    for (; i < args->count; ++i) {
        int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, argv[i], -1, NULL, 0);
        if (!n) break;
        wchar_t *raw = allocate((size_t)n * sizeof *raw);
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, argv[i], -1, raw, n);
        wide[i] = quote_arg(raw);
        if (!i) program = raw;
        else free(raw);
    }
    wide[i] = NULL;
    intptr_t status = -1;
    FILE *f = input ? open_file(input, 0) : NULL;
    if (f) AcquireSRWLockExclusive(&stdin_lock);
    lock_tasks();
    int saved = f ? _dup(0) : -1;
    if (i == args->count && (!input || (saved >= 0 && _dup2(_fileno(f), 0) == 0)))
        status = _wspawnvp(_P_NOWAIT, program, (const wchar_t *const *)wide);
    if (saved >= 0) {
        if (_dup2(saved, 0) != 0) abort();
        _close(saved);
    }
    unlock_tasks();
    if (f) {
        ReleaseSRWLockExclusive(&stdin_lock);
        fclose(f);
    }
    while (i) free(wide[--i]);
    free(program);
    free(wide);
    free(argv);
    int exit_code;
    if (status == -1 || _cwait(&exit_code, status, _WAIT_CHILD) == -1) goto failed;
    out->value = exit_code;
#else
    pid_t pid;
    posix_spawn_file_actions_t actions;
    int err = posix_spawn_file_actions_init(&actions);
    if (!err) {
        if (input) err = posix_spawn_file_actions_addopen(&actions, 0, (char *)input->bytes, O_RDONLY, 0);
        if (!err) {
            lock_tasks();
            err = posix_spawnp(&pid, argv[0], &actions, NULL, argv, environ);
            unlock_tasks();
        }
        posix_spawn_file_actions_destroy(&actions);
    }
    free(argv);
    if (err) goto failed;
    int status;
    while (waitpid(pid, &status, 0) < 0) { if (errno != EINTR) goto failed; }
    out->value = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
    return;
failed:
    out->code = from("process");
    out->message = from("Cannot start or wait for process");
}

void ion_run(ExitStatus *out, Strings *args) { run(out, args, NULL); }
void ion_run_input(ExitStatus *out, Strings *args, Text *path) { run(out, args, path); }
