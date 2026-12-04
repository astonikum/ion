typedef struct TempFile { struct TempFile *prev; char *path; } TempFile;
static TempFile *temp_files;

static void cleanup_files(void) {
    while (temp_files) {
        TempFile *item = temp_files;
        temp_files = item->prev;
#ifdef _WIN32
        int n = MultiByteToWideChar(CP_UTF8, 0, item->path, -1, NULL, 0);
        wchar_t *wide = allocate((size_t)n * sizeof *wide);
        MultiByteToWideChar(CP_UTF8, 0, item->path, -1, wide, n);
        DeleteFileW(wide);
        free(wide);
#else
        unlink(item->path);
#endif
        free(item->path);
        free(item);
    }
}

static void temp_file(Read *out, Text *content, const char *suffix) {
    *out = (Read){0};
    lock_tasks();
    static int registered;
    if (!registered) registered = atexit(cleanup_files) == 0;
    int ready = registered;
    unlock_tasks();
    if (!ready) goto failure;
    char *path;
    FILE *f;
#ifdef _WIN32
    wchar_t dir[MAX_PATH + 1], wide[MAX_PATH + 4];
    DWORD length = GetTempPathW(MAX_PATH + 1, dir);
    if (!length || length > MAX_PATH || !GetTempFileNameW(dir, L"ion", 0, wide)) goto failure;
    if (*suffix) {
        wchar_t named[MAX_PATH + 4];
        size_t last = wcslen(wide);
        size_t extension = strlen(suffix);
        memcpy(named, wide, last * sizeof *wide);
        for (size_t i = 0; i <= extension; ++i) named[last + i] = (unsigned char)suffix[i];
        if (!MoveFileW(wide, named)) { DeleteFileW(wide); goto failure; }
        memcpy(wide, named, (last + extension + 1) * sizeof *wide);
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    if (!n) { DeleteFileW(wide); goto failure; }
    path = allocate((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, n, NULL, NULL);
    f = _wfopen(wide, L"wb");
#else
    lock_tasks();
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    size_t size = strlen(dir) + sizeof "/ion-XXXXXX" + strlen(suffix);
    path = allocate(size);
    snprintf(path, size, "%s/ion-XXXXXX%s", dir, suffix);
    unlock_tasks();
    int fd = mkstemps(path, (int)strlen(suffix));
    if (fd < 0) { free(path); goto failure; }
    f = fdopen(fd, "wb");
    if (!f) close(fd);
#endif
    TempFile *item = allocate(sizeof *item);
    lock_tasks();
    *item = (TempFile){temp_files, path};
    temp_files = item;
    unlock_tasks();
    if (!f) goto failure;
    size_t written = fwrite(content->bytes, 1, content->header.len, f);
    if (fclose(f) || written != content->header.len) goto failure;
    out->value = from(path);
    return;
failure:
    out->code = from("io");
    out->message = from("Cannot create temporary file");
}

void ion_temp_text(Read *out, Text *content) { temp_file(out, content, ""); }

void ion_compiler_temp(Read *out, Text *content, int32_t ir) {
    temp_file(out, content, ir ? ".ll" : ".o");
}
