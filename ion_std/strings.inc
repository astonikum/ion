static Text *text(size_t n) {
    if (n > SIZE_MAX - sizeof(Text) - 1) abort();
    Text *s = allocate(sizeof(Text) + n + 1);
    s->header.refs = 1;
    s->header.len = n;
    s->bytes[n] = 0;
    pin(s);
    release(s);
    return s;
}

static Text *from(const char *p) {
    Text *s = text(strlen(p));
    memcpy(s->bytes, p, s->header.len);
    return s;
}

Text *ion_from_bytes(const char *p, size_t n) {
    Text *s = text(n);
    memcpy(s->bytes, p, n);
    return s;
}

const char *ion_bytes(Text *value) { return (const char *)value->bytes; }

Text *ion_concat(Text *a, Text *b) {
    if (a->header.len > SIZE_MAX - b->header.len) abort();
    Text *s = text(a->header.len + b->header.len);
    memcpy(s->bytes, a->bytes, a->header.len);
    memcpy(s->bytes + a->header.len, b->bytes, b->header.len);
    return s;
}

int ion_compare(Text *a, Text *b) {
    int diff = memcmp(a->bytes, b->bytes, a->header.len < b->header.len ? a->header.len : b->header.len);
    return diff ? diff : (a->header.len > b->header.len) - (a->header.len < b->header.len);
}

uint64_t ion_len(Text *s) {
    size_t n = 0;
    for (size_t i = 0; i < s->header.len; ++i) n += (s->bytes[i] & 192) != 128;
    return n;
}

static int valid(const unsigned char *p, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = p[i++];
        if (c < 128) continue;
        if (c < 194 || c > 244) return 0;
        size_t tail = c < 224 ? 1 : c < 240 ? 2 : 3;
        if (n - i < tail) return 0;
        if ((c == 224 && p[i] < 160) || (c == 237 && p[i] >= 160) ||
            (c == 240 && p[i] < 144) || (c == 244 && p[i] >= 144)) return 0;
        while (tail--) if ((p[i++] & 192) != 128) return 0;
    }
    return 1;
}

uint64_t ion_byte_len(Text *s) { return s->header.len; }

int32_t ion_byte_at(Text *s, uint64_t index) {
    return index < s->header.len ? s->bytes[index] : -1;
}

Text *ion_string_from_int(int32_t value) {
    char buffer[sizeof "-2147483648"];
    snprintf(buffer, sizeof buffer, "%" PRId32, value);
    return from(buffer);
}

int32_t ion_string_to_int(Text *s) {
    const char *start = (const char *)s->bytes;
    const char *digit = start + (*start == '+' || *start == '-');
    char *end;
    errno = 0;
    intmax_t value = strtoimax(start, &end, 10);
    if (*digit < '0' || *digit > '9' || end != start + s->header.len) {
        fputs("string.to_int: expected a decimal integer\n", stderr);
        abort();
    }
    if (errno == ERANGE || value < INT32_MIN || value > INT32_MAX) {
        fputs("string.to_int: integer outside int range\n", stderr);
        abort();
    }
    return (int32_t)value;
}

void ion_slice(Read *out, Text *s, uint64_t start, uint64_t end) {
    *out = (Read){0};
    if (start > end || end > s->header.len ||
        (s->bytes[start] & 192) == 128 || (s->bytes[end] & 192) == 128) {
        out->code = from("range");
        out->message = from("Invalid UTF-8 byte range");
        return;
    }
    out->value = text(end - start);
    memcpy(out->value->bytes, s->bytes + start, end - start);
}

void ion_from_scalar(Read *out, int32_t cp) {
    *out = (Read){0};
    if (cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
        out->code = from("range");
        out->message = from("Invalid Unicode scalar");
        return;
    }
    size_t n = cp < 128 ? 1 : cp < 2048 ? 2 : cp < 65536 ? 3 : 4;
    Text *s = text(n);
    for (size_t i = n - 1; i > 0; --i) {
        s->bytes[i] = 128 | (cp & 63);
        cp >>= 6;
    }
    s->bytes[0] = (unsigned char)(cp | (n == 1 ? 0 : n == 2 ? 192 : n == 3 ? 224 : 240));
    out->value = s;
}

int ion_starts_with(Text *s, Text *prefix) {
    return prefix->header.len <= s->header.len && !memcmp(s->bytes, prefix->bytes, prefix->header.len);
}

int ion_ends_with(Text *s, Text *suffix) {
    return suffix->header.len <= s->header.len &&
        !memcmp(s->bytes + s->header.len - suffix->header.len, suffix->bytes, suffix->header.len);
}

int ion_contains(Text *s, Text *needle) {
    if (!needle->header.len) return 1;
    if (needle->header.len > s->header.len) return 0;
    size_t count = s->header.len - needle->header.len + 1;
    const unsigned char *start = s->bytes;
    while (count) {
        const unsigned char *match = memchr(start, needle->bytes[0], count);
        if (!match) return 0;
        if (!memcmp(match, needle->bytes, needle->header.len)) return 1;
        count -= (size_t)(match - start) + 1;
        start = match + 1;
    }
    return 0;
}
