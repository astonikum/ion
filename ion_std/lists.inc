Strings *ion_list_new(void) {
    Strings *list = allocate(sizeof *list);
    *list = (Strings){{1, SIZE_MAX}, 0, 0, NULL};
    pin(list);
    release(list);
    return list;
}

uint64_t ion_list_len(Strings *list) { return list->count; }

void ion_list_push(Strings *list, Text *value) {
    if (list->count == list->capacity) {
        if (list->capacity > SIZE_MAX / sizeof(Text *) / 2) abort();
        size_t cap = list->capacity ? list->capacity * 2 : 8;
        Text **items = realloc(list->items, cap * sizeof *items);
        if (!items) abort();
        list->items = items;
        list->capacity = cap;
    }
    if (value->header.refs) ++value->header.refs;
    list->items[list->count++] = value;
}

void ion_list_get(Read *out, Strings *list, uint64_t index) {
    *out = (Read){0};
    if (index >= list->count) {
        out->code = from("range");
        out->message = from("List index out of range");
        return;
    }
    out->value = list->items[index];
    pin(out->value);
}

void ion_list_pop(Read *out, Strings *list) {
    ion_list_get(out, list, list->count - 1);
    if (!out->code) release(list->items[--list->count]);
}

Text *ion_list_join(Strings *list, Text *sep) {
    size_t size = 0;
    for (size_t i = 0; i < list->count; ++i) {
        if (i && sep->header.len > SIZE_MAX - size) abort();
        if (i) size += sep->header.len;
        if (list->items[i]->header.len > SIZE_MAX - size) abort();
        size += list->items[i]->header.len;
    }
    Text *out = text(size);
    unsigned char *p = out->bytes;
    for (size_t i = 0; i < list->count; ++i) {
        if (i) { memcpy(p, sep->bytes, sep->header.len); p += sep->header.len; }
        Text *item = list->items[i];
        memcpy(p, item->bytes, item->header.len);
        p += item->header.len;
    }
    return out;
}
