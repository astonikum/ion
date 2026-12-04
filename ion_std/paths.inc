void ion_canonical(Read *out, Text *path) {
    *out = (Read){0};
    if (!path->header.len || memchr(path->bytes, 0, path->header.len)) goto failed;
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, NULL, 0);
    if (!n) goto failed;
    wchar_t *wide = allocate((size_t)n * sizeof *wide);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)path->bytes, -1, wide, n);
    HANDLE h = CreateFileW(wide, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(wide);
    if (h == INVALID_HANDLE_VALUE) goto failed;
    DWORD size = GetFinalPathNameByHandleW(h, NULL, 0, 0);
    wchar_t *resolved = size ? allocate((size_t)size * sizeof *resolved) : NULL;
    DWORD length = size ? GetFinalPathNameByHandleW(h, resolved, size, 0) : 0;
    CloseHandle(h);
    if (!length || length >= size) { free(resolved); goto failed; }
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, resolved, -1, NULL, 0, NULL, NULL);
    if (bytes) {
        out->value = text((size_t)bytes - 1);
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, resolved, -1, (char *)out->value->bytes, bytes, NULL, NULL);
    }
    free(resolved);
    if (!bytes) goto failed;
#else
    char *resolved = realpath((char *)path->bytes, NULL);
    if (!resolved) goto failed;
    if (valid((unsigned char *)resolved, strlen(resolved))) out->value = from(resolved);
    free(resolved);
    if (!out->value) goto failed;
#endif
    return;
failed:
    out->code = from("path");
    out->message = from("Cannot resolve path");
}

Text *ion_path_separator(void) {
#ifdef _WIN32
    return from("\\");
#else
    return from("/");
#endif
}

static int path_separator(unsigned char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

#ifdef _WIN32
static int path_drive(const unsigned char *bytes, size_t length) {
    unsigned char letter = bytes[0] | 32;
    return length >= 2 && bytes[1] == ':' && letter >= 'a' && letter <= 'z';
}
#endif

Text *ion_path_join(Text *left, Text *right) {
    if (!left->header.len || path_separator(right->bytes[0])) return right;
    if (!right->header.len) return left;
#ifdef _WIN32
    if (path_drive(right->bytes, right->header.len)) return right;
    if (left->header.len == 2 && path_drive(left->bytes, left->header.len)) return ion_concat(left, right);
#endif
    if (path_separator(left->bytes[left->header.len - 1])) return ion_concat(left, right);
    return ion_concat(ion_concat(left, ion_path_separator()), right);
}

static size_t path_root(Text *path) {
    const unsigned char *bytes = path->bytes;
#ifdef _WIN32
    size_t length = path->header.len;
    if (path_drive(bytes, length)) return 2 + path_separator(bytes[2]);
    if (length >= 2 && path_separator(bytes[0]) && path_separator(bytes[1])) {
        size_t i = 2;
        if (length >= 4 && bytes[2] == '?' && path_separator(bytes[3])) {
            if (path_drive(bytes + 4, length - 4)) return 6 + path_separator(bytes[6]);
            if (length >= 8 && (bytes[4] | 32) == 'u' && (bytes[5] | 32) == 'n' &&
                (bytes[6] | 32) == 'c' && path_separator(bytes[7])) i = 8;
        }
        while (i < path->header.len && !path_separator(bytes[i])) ++i;
        while (i < path->header.len && path_separator(bytes[i])) ++i;
        while (i < path->header.len && !path_separator(bytes[i])) ++i;
        return i;
    }
#endif
    return (size_t)path_separator(bytes[0]);
}

static size_t path_name(Text *path, size_t root, size_t *end) {
    *end = path->header.len;
    while (*end > root && path_separator(path->bytes[*end - 1])) --*end;
    size_t start = *end;
    while (start > root && !path_separator(path->bytes[start - 1])) --start;
    return start;
}

Text *ion_path_basename(Text *path) {
    size_t end;
    size_t start = path_name(path, path_root(path), &end);
    return ion_from_bytes((char *)path->bytes + start, end - start);
}

Text *ion_path_parent(Text *path) {
    size_t end, root = path_root(path);
    size_t start = path_name(path, root, &end);
    while (start > root && path_separator(path->bytes[start - 1])) --start;
    return start ? ion_from_bytes((char *)path->bytes, start) : from(".");
}

Text *ion_path_extension(Text *path) {
    size_t end;
    size_t start = path_name(path, path_root(path), &end);
    size_t dot = end;
    while (dot > start && path->bytes[dot - 1] != '.') --dot;
    if (dot <= start + 1 || (end == start + 2 && path->bytes[start] == '.' && path->bytes[start + 1] == '.'))
        return from("");
    return ion_from_bytes((char *)path->bytes + dot - 1, end - dot + 1);
}
