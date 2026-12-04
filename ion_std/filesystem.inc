#ifdef _WIN32
typedef struct _stat64 FileInfo;
#define file_stat _wstat64
#define file_mkdir(path) _wmkdir(path)
#define file_rmdir _wrmdir
#define file_unlink _wunlink
#define FILE_KIND(mode) ((mode) & _S_IFMT)
#define FILE_REG _S_IFREG
#define FILE_DIR _S_IFDIR
typedef wchar_t PathChar;
#else
typedef struct stat FileInfo;
#define file_stat stat
#define file_mkdir(path) mkdir(path, 0777)
#define file_rmdir rmdir
#define file_unlink unlink
#define FILE_KIND(mode) ((mode) & S_IFMT)
#define FILE_REG S_IFREG
#define FILE_DIR S_IFDIR
typedef char PathChar;
#endif

static PathChar *native_path(Text *path) {
    if (!path->header.len || !os_text(path)) return NULL;
#ifdef _WIN32
    return wide_text(path);
#else
    return (char *)path->bytes;
#endif
}

static void free_path(PathChar *path) {
#ifdef _WIN32
    free(path);
#else
    (void)path;
#endif
}

static const char *fs_error(int error) {
    switch (error) {
    case ENOENT:
    case ENOTDIR: return "not_found";
    case EEXIST: return "already_exists";
    case EACCES:
    case EPERM: return "permission";
    case EINVAL: return "invalid_argument";
    default: return "io";
    }
}

static int file_info(Text *path, FileInfo *info) {
    PathChar *native = native_path(path);
    if (!native) return EINVAL;
    int error = file_stat(native, info) ? errno : 0;
    free_path(native);
    return error;
}

static void query_file(BoolResult *out, Text *path, int kind) {
    *out = (BoolResult){0};
    FileInfo info;
    int error = file_info(path, &info);
    if (!error) out->value = !kind || FILE_KIND(info.st_mode) == kind;
    else if (error != ENOENT && error != ENOTDIR) {
        out->code = from(fs_error(error));
        out->message = from("Cannot inspect path");
    }
}

void ion_fs_exists(BoolResult *out, Text *path) { query_file(out, path, 0); }
void ion_fs_is_file(BoolResult *out, Text *path) { query_file(out, path, FILE_REG); }
void ion_fs_is_dir(BoolResult *out, Text *path) { query_file(out, path, FILE_DIR); }

void ion_fs_size(U64Result *out, Text *path) {
    *out = (U64Result){0};
    FileInfo info;
    int error = file_info(path, &info);
    if (!error && FILE_KIND(info.st_mode) == FILE_REG && info.st_size >= 0)
        out->value = (uint64_t)info.st_size;
    else {
        out->code = from(error ? fs_error(error) : "invalid_argument");
        out->message = from("Cannot read size of a regular file");
    }
}

static void make_directory(Status *out, Text *path, int existing_ok) {
    *out = (Status){0};
    PathChar *native = native_path(path);
    int error = !native ? EINVAL : file_mkdir(native) ? errno : 0;
    free_path(native);
    if (error == EEXIST && existing_ok) {
        FileInfo info;
        if (!file_info(path, &info) && FILE_KIND(info.st_mode) == FILE_DIR) return;
    }
    if (error) failure(out, fs_error(error), "Cannot create directory");
}

void ion_fs_mkdir(Status *out, Text *path) { make_directory(out, path, 1); }
void ion_fs_mkdir_new(Status *out, Text *path) { make_directory(out, path, 0); }

void ion_fs_mkdir_all(Status *out, Text *path) {
    *out = (Status){0};
    if (!path->header.len || !os_text(path)) {
        failure(out, "invalid_argument", "Invalid directory path");
        return;
    }
    size_t i = path_root(path);
    while (i < path->header.len) {
        while (i < path->header.len && path_separator(path->bytes[i])) ++i;
        if (i == path->header.len) return;
        while (i < path->header.len && !path_separator(path->bytes[i])) ++i;
        if (i == path->header.len) break;
        void *mark = ion_mark();
        ion_fs_mkdir(out, ion_from_bytes((char *)path->bytes, i));
        if (out->code) return;
        ion_reset(mark);
    }
    ion_fs_mkdir(out, path);
}

static void remove_path(Status *out, Text *path, int directory) {
    *out = (Status){0};
    PathChar *native = native_path(path);
    int error = !native ? EINVAL : (directory ? file_rmdir(native) : file_unlink(native)) ? errno : 0;
    free_path(native);
    if (error) failure(out, fs_error(error), directory ? "Cannot remove directory" : "Cannot remove file");
}

void ion_fs_remove_file(Status *out, Text *path) { remove_path(out, path, 0); }
void ion_fs_rmdir(Status *out, Text *path) { remove_path(out, path, 1); }

void ion_fs_rename(Status *out, Text *source, Text *target) {
    *out = (Status){0};
    PathChar *src = native_path(source), *dst = native_path(target);
    const char *code = NULL;
    if (!src || !dst) code = "invalid_argument";
#ifdef _WIN32
    else if (!MoveFileExW(src, dst, MOVEFILE_REPLACE_EXISTING)) {
        DWORD error = GetLastError();
        code = error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? "not_found" :
               error == ERROR_ACCESS_DENIED ? "permission" : "io";
    }
#else
    else if (rename(src, dst)) code = fs_error(errno);
#endif
    free_path(src);
    free_path(dst);
    if (code) failure(out, code, "Cannot rename path");
}

static int add_entry(Collection *items, Text *name) {
    if (!name) return 0;
    if (strcmp((char *)name->bytes, ".") && strcmp((char *)name->bytes, ".."))
        ion_args_push(items, name);
    return 1;
}

void ion_fs_list_dir(ArrayResult *out, Text *path) {
    *out = (ArrayResult){0};
    PathChar *native = native_path(path);
    const char *code = "invalid_argument";
    if (!native) goto done;
    Collection *items = ion_args_new();
#ifdef _WIN32
    size_t len = wcslen(native);
    wchar_t *pattern = allocate((len + 3) * sizeof *pattern);
    memcpy(pattern, native, len * sizeof *pattern);
    if (native[len - 1] != L'\\' && native[len - 1] != L'/') pattern[len++] = L'\\';
    pattern[len++] = L'*';
    pattern[len] = 0;
    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(pattern, &entry);
    DWORD error = search == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        DWORD attrs = GetFileAttributesW(native);
        if (error == ERROR_FILE_NOT_FOUND && attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY))
            code = NULL;
        else code = error == ERROR_PATH_NOT_FOUND || error == ERROR_FILE_NOT_FOUND ? "not_found" :
                    error == ERROR_ACCESS_DENIED ? "permission" : "io";
    } else {
        code = NULL;
        do {
            if (!add_entry(items, utf8_text(entry.cFileName))) { code = "invalid_utf8"; break; }
        } while (FindNextFileW(search, &entry));
        if (!code && GetLastError() != ERROR_NO_MORE_FILES) code = "io";
        if (!FindClose(search) && !code) code = "io";
    }
#else
    DIR *dir = opendir(native);
    if (!dir) code = fs_error(errno);
    else {
        code = NULL;
        for (;;) {
            errno = 0;
            struct dirent *entry = readdir(dir);
            if (!entry) {
                if (errno) code = fs_error(errno);
                break;
            }
            if (!add_entry(items, utf8_text(entry->d_name))) { code = "invalid_utf8"; break; }
        }
        if (closedir(dir) && !code) code = fs_error(errno);
    }
#endif
    if (!code) out->value = items;
done:
    free_path(native);
    if (code) {
        out->code = from(code);
        out->message = from("Cannot list directory");
    }
}

Collection *ion_byte_array_new(void) { return ion_collection_new(0, CELL_UNSIGNED); }
uint64_t ion_byte_array_at(Collection *bytes, uint64_t index) { return bytes->items[index]; }

void ion_fs_read_bytes(ArrayResult *out, Text *path) {
    *out = (ArrayResult){0};
    FILE *f = open_file(path, 0);
    if (!f) {
        out->code = from(fs_error(errno));
        out->message = from("Cannot open file for reading");
        return;
    }
    Collection *bytes = ion_byte_array_new();
    unsigned char buffer[8192];
    size_t n;
    while ((n = fread(buffer, 1, sizeof buffer, f))) {
        for (size_t i = 0; i < n; ++i) ion_collection_push(bytes, buffer[i], 0);
    }
    int error = ferror(f);
    if (fclose(f) || error) {
        out->code = from("io");
        out->message = from("Cannot read file");
        return;
    }
    out->value = bytes;
}

static void write_bytes(Status *out, Text *path, Collection *bytes, int append) {
    *out = (Status){0};
    FILE *f = open_file(path, append ? 2 : 1);
    if (!f) {
        failure(out, fs_error(errno), "Cannot open file for writing");
        return;
    }
    unsigned char buffer[8192];
    int short_write = 0;
    for (size_t offset = 0; offset < bytes->count;) {
        size_t n = bytes->count - offset;
        if (n > sizeof buffer) n = sizeof buffer;
        for (size_t i = 0; i < n; ++i) buffer[i] = (unsigned char)bytes->items[offset + i];
        if (fwrite(buffer, 1, n, f) != n) { short_write = 1; break; }
        offset += n;
    }
    if (fclose(f) || short_write) failure(out, "io", "Cannot write file");
}

void ion_fs_write_bytes(Status *out, Text *path, Collection *bytes) { write_bytes(out, path, bytes, 0); }
void ion_fs_append_bytes(Status *out, Text *path, Collection *bytes) { write_bytes(out, path, bytes, 1); }
