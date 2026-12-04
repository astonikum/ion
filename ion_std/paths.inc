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
