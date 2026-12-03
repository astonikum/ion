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

void ion_temp_text(Read *out, Text *content) {
    *out = (Read){0};
    if (!temp_files && atexit(cleanup_files) != 0) goto failure;
    char *path;
    FILE *f;
#ifdef _WIN32
    wchar_t dir[MAX_PATH + 1], wide[MAX_PATH + 1];
    DWORD length = GetTempPathW(MAX_PATH + 1, dir);
    if (!length || length > MAX_PATH || !GetTempFileNameW(dir, L"ion", 0, wide)) goto failure;
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, NULL, 0, NULL, NULL);
    path = allocate((size_t)n);
    WideCharToMultiByte(CP_UTF8, 0, wide, -1, path, n, NULL, NULL);
    f = _wfopen(wide, L"wb");
#else
    const char *dir = getenv("TMPDIR");
    if (!dir || !*dir) dir = "/tmp";
    path = allocate(strlen(dir) + sizeof "/ion-XXXXXX");
    sprintf(path, "%s/ion-XXXXXX", dir);
    int fd = mkstemp(path);
    if (fd < 0) { free(path); goto failure; }
    f = fdopen(fd, "wb");
    if (!f) close(fd);
#endif
    TempFile *item = allocate(sizeof *item);
    *item = (TempFile){temp_files, path};
    temp_files = item;
    if (!f) goto failure;
    size_t written = fwrite(content->bytes, 1, content->header.len, f);
    if (fclose(f) || written != content->header.len) goto failure;
    out->value = from(path);
    return;
failure:
    out->code = from("io");
    out->message = from("Cannot create temporary file");
}
