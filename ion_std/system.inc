typedef struct { Text *code, *message; int32_t value; } BoolResult;
typedef struct { Text *code, *message; uint64_t value; } U64Result;
typedef struct { Text *code, *message; int64_t value; } I64Result;
typedef struct { Text *code, *message; Collection *value; } ArrayResult;

static int os_text(Text *s) {
    return !memchr(s->bytes, 0, s->header.len);
}

#ifdef _WIN32
static wchar_t *wide_text(Text *s) {
    if (!os_text(s)) return NULL;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)s->bytes, -1, NULL, 0);
    if (!n) return NULL;
    wchar_t *wide = allocate((size_t)n * sizeof *wide);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (char *)s->bytes, -1, wide, n);
    return wide;
}

static Text *utf8_text(const wchar_t *wide) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, NULL, 0, NULL, NULL);
    if (!n) return NULL;
    Text *s = text((size_t)n - 1);
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, (char *)s->bytes, n, NULL, NULL);
    return s;
}
#else
static Text *utf8_text(const char *s) {
    return valid((const unsigned char *)s, strlen(s)) ? from(s) : NULL;
}
#endif

static Read read_system_text(Text *value, const char *code, const char *message) {
    if (value) return (Read){.value = value};
    return (Read){from(code), from(message), NULL};
}

void ion_process_cwd(Read *out) {
#ifdef _WIN32
    DWORD capacity = GetCurrentDirectoryW(0, NULL);
    wchar_t *dir = capacity ? allocate((size_t)capacity * sizeof *dir) : NULL;
    DWORD length = capacity ? GetCurrentDirectoryW(capacity, dir) : 0;
    Text *value = length && length < capacity ? utf8_text(dir) : NULL;
#else
    char *dir = getcwd(NULL, 0);
    Text *value = dir ? utf8_text(dir) : NULL;
#endif
    free(dir);
    *out = read_system_text(value, "path", "Cannot read current directory as UTF-8");
}

void ion_process_chdir(Status *out, Text *path) {
    *out = (Status){0};
#ifdef _WIN32
    wchar_t *wide = wide_text(path);
    int ok = wide && SetCurrentDirectoryW(wide);
    free(wide);
#else
    int ok = os_text(path) && chdir((char *)path->bytes) == 0;
#endif
    if (!ok) failure(out, "path", "Cannot change current directory");
}

uint64_t ion_process_pid(void) {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return (uint64_t)getpid();
#endif
}

void ion_process_executable(Read *out) {
    Text *value = NULL;
#ifdef _WIN32
    for (DWORD cap = 256; cap <= 32768; cap *= 2) {
        wchar_t *path = allocate((size_t)cap * sizeof *path);
        DWORD len = GetModuleFileNameW(NULL, path, cap);
        if (len && len < cap) value = utf8_text(path);
        free(path);
        if (len < cap) break;
    }
#elif defined(__APPLE__)
    uint32_t cap = 0;
    _NSGetExecutablePath(NULL, &cap);
    if (cap) {
        char *path = allocate(cap);
        if (_NSGetExecutablePath(path, &cap) == 0) {
            char *resolved = realpath(path, NULL);
            value = utf8_text(resolved ? resolved : path);
            free(resolved);
        }
        free(path);
    }
#elif defined(__linux__)
    for (size_t cap = 256; cap <= 1024 * 1024; cap *= 2) {
        char *path = allocate(cap + 1);
        ssize_t len = readlink("/proc/self/exe", path, cap);
        if (len >= 0 && (size_t)len < cap) {
            path[len] = 0;
            value = utf8_text(path);
        }
        free(path);
        if (len < 0 || (size_t)len < cap) break;
    }
#endif
    *out = read_system_text(value, "path", "Cannot read executable path as UTF-8");
}

static int env_name(Text *name) {
    return name->header.len && os_text(name) && !memchr(name->bytes, '=', name->header.len);
}

void ion_env_get(Read *out, Text *name) {
    if (!env_name(name)) {
        *out = read_system_text(NULL, "invalid_argument", "Invalid environment variable name");
        return;
    }
    Text *value = NULL;
    int missing = 0;
#ifdef _WIN32
    wchar_t *key = wide_text(name);
    if (!key) {
        *out = read_system_text(NULL, "invalid_argument", "Invalid environment variable name");
        return;
    }
    for (;;) {
        SetLastError(ERROR_SUCCESS);
        DWORD len = GetEnvironmentVariableW(key, NULL, 0);
        if (!len) {
            DWORD error = GetLastError();
            missing = error == ERROR_ENVVAR_NOT_FOUND;
            if (error == ERROR_SUCCESS) value = from("");
            break;
        }
        wchar_t *data = allocate((size_t)len * sizeof *data);
        SetLastError(ERROR_SUCCESS);
        DWORD copied = GetEnvironmentVariableW(key, data, len);
        DWORD error = GetLastError();
        if (copied && copied < len) value = utf8_text(data);
        if (!copied && error == ERROR_SUCCESS) value = from("");
        missing = !copied && error == ERROR_ENVVAR_NOT_FOUND;
        free(data);
        if (copied < len) break;
    }
    free(key);
#else
    lock_tasks();
    const char *data = getenv((char *)name->bytes);
    missing = !data;
    if (data) value = utf8_text(data);
    unlock_tasks();
#endif
    *out = read_system_text(value, missing ? "not_found" : "environment",
                            missing ? "Environment variable not found" : "Cannot read environment variable as UTF-8");
}

static void change_env(Status *out, Text *name, Text *value) {
    *out = (Status){0};
    if (!env_name(name) || (value && !os_text(value))) {
        failure(out, "invalid_argument", "Invalid environment variable name or value");
        return;
    }
#ifdef _WIN32
    wchar_t *key = wide_text(name);
    wchar_t *data = value ? wide_text(value) : NULL;
    int ok = key && (!value || data) &&
             (SetEnvironmentVariableW(key, data) || (!value && GetLastError() == ERROR_ENVVAR_NOT_FOUND));
    free(data);
    free(key);
#else
    lock_tasks();
    int ok = value ? setenv((char *)name->bytes, (char *)value->bytes, 1) == 0
                   : unsetenv((char *)name->bytes) == 0;
    unlock_tasks();
#endif
    if (!ok) failure(out, "environment", "Cannot change environment variable");
}

void ion_env_set(Status *out, Text *name, Text *value) { change_env(out, name, value); }
void ion_env_unset(Status *out, Text *name) { change_env(out, name, NULL); }

Text *ion_os_platform(void) {
#if defined(_WIN32)
    return from("windows");
#elif defined(__APPLE__)
    return from("macos");
#elif defined(__linux__)
    return from("linux");
#else
    return from("unix");
#endif
}

Text *ion_os_arch(void) {
#if defined(__aarch64__) || defined(_M_ARM64)
    return from("aarch64");
#elif defined(__x86_64__) || defined(_M_X64)
    return from("x86_64");
#elif defined(__riscv) && __riscv_xlen == 64
    return from("riscv64");
#else
    return from("unknown");
#endif
}

uint64_t ion_os_cpu_count(void) {
#ifdef _WIN32
    DWORD count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
#else
    long count = sysconf(_SC_NPROCESSORS_ONLN);
#endif
    return count > 0 ? (uint64_t)count : 1;
}

void ion_os_hostname(Read *out) {
    Text *value = NULL;
#ifdef _WIN32
    wchar_t hostname[MAX_COMPUTERNAME_LENGTH + 1];
    DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
    if (GetComputerNameW(hostname, &len)) value = utf8_text(hostname);
#else
    struct utsname identity;
    if (!uname(&identity)) value = utf8_text(identity.nodename);
#endif
    *out = read_system_text(value, "system", "Cannot read host name as UTF-8");
}

void ion_time_unix_ms(I64Result *out) {
    *out = (I64Result){0};
#ifdef _WIN32
    FILETIME time;
    GetSystemTimeAsFileTime(&time);
    uint64_t ticks = ((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime;
    out->value = (int64_t)(ticks / 10000) - INT64_C(11644473600000);
#else
    struct timespec time;
    if (clock_gettime(CLOCK_REALTIME, &time)) {
        out->code = from("clock");
        out->message = from("Cannot read wall clock");
        return;
    }
    out->value = (int64_t)time.tv_sec * 1000 + time.tv_nsec / 1000000;
#endif
}

void ion_time_monotonic_ns(U64Result *out) {
    *out = (U64Result){0};
#ifdef _WIN32
    LARGE_INTEGER ticks, frequency;
    if (QueryPerformanceFrequency(&frequency) && QueryPerformanceCounter(&ticks)) {
        uint64_t freq = (uint64_t)frequency.QuadPart, count = (uint64_t)ticks.QuadPart;
        out->value = count / freq * UINT64_C(1000000000) +
            (uint64_t)((long double)(count % freq) * 1000000000 / freq);
        return;
    }
#else
    struct timespec time;
    if (!clock_gettime(CLOCK_MONOTONIC, &time)) {
        out->value = (uint64_t)time.tv_sec * UINT64_C(1000000000) + (uint64_t)time.tv_nsec;
        return;
    }
#endif
    out->code = from("clock");
    out->message = from("Cannot read monotonic clock");
}

void ion_time_sleep_ms(Status *out, uint64_t duration) {
    *out = (Status){0};
#ifdef _WIN32
    while (duration >= INFINITE) {
        Sleep(INFINITE - 1);
        duration -= INFINITE - 1;
    }
    Sleep((DWORD)duration);
#else
    struct timespec time = {(time_t)(duration / 1000), (long)(duration % 1000) * 1000000};
    while (nanosleep(&time, &time)) {
        if (errno == EINTR) continue;
        failure(out, "clock", "Cannot sleep");
        return;
    }
#endif
}

void ion_io_flush(Status *out) {
    *out = (Status){0};
    if (fflush(stdout)) failure(out, "io", "Cannot flush standard output");
}

void ion_io_write_error(Status *out, Text *s) {
    *out = (Status){0};
    console();
    if (fwrite(s->bytes, 1, s->header.len, stderr) != s->header.len)
        failure(out, "io", "Cannot write to standard error");
}

int32_t ion_io_is_terminal(int32_t stream) {
    if (stream < 0 || stream > 2) return 0;
    FILE *f = stream == 0 ? stdin : stream == 1 ? stdout : stderr;
#ifdef _WIN32
    return _isatty(_fileno(f)) != 0;
#else
    return isatty(fileno(f)) != 0;
#endif
}
