static Text *as_text(uint64_t value) { return (Text *)(uintptr_t)value; }

static void retain(uint64_t value, int kind) {
    if (kind == CELL_TEXT && as_text(value)->header.refs) ++as_text(value)->header.refs;
}

static void drop(uint64_t value, int kind) {
    if (kind == CELL_TEXT) release(as_text(value));
}

static void clear(Collection *c) {
    if (c->key) {
        for (size_t i = 0; i < c->capacity; ++i) {
            uint64_t *slot = c->items + 3 * i;
            if (!slot[0]) continue;
            drop(slot[1], c->key);
            drop(slot[2], c->value);
            slot[0] = 0;
        }
    } else {
        for (size_t i = 0; i < c->count; ++i) drop(c->items[i], c->value);
    }
    c->count = 0;
}

Collection *ion_collection_new(int key, int value) {
    Collection *c = allocate(sizeof *c);
    *c = (Collection){{1, SIZE_MAX}, 0, 0, NULL, key, value};
    pin(c);
    release(c);
    return c;
}

uint64_t ion_collection_len(Collection *c) { return c->count; }
void ion_collection_clear(Collection *c) { clear(c); }

static int less(uint64_t a, uint64_t b, int kind) {
    if (kind == CELL_TEXT) return ion_compare(as_text(a), as_text(b)) < 0;
    if (kind == CELL_SIGNED) return (int64_t)a < (int64_t)b;
    if (kind == CELL_FLOAT) {
        double left, right;
        memcpy(&left, &a, sizeof left);
        memcpy(&right, &b, sizeof right);
        return !isnan(left) && (isnan(right) || left < right);
    }
    return a < b;
}

static size_t next_capacity(Collection *c, size_t width) {
    if (c->capacity > SIZE_MAX / sizeof(uint64_t) / width / 2) abort();
    return c->capacity ? c->capacity * 2 : 8;
}

static void reserve_one(Collection *c) {
    if (c->count < c->capacity) return;
    size_t cap = next_capacity(c, 1);
    uint64_t *items = realloc(c->items, cap * sizeof *items);
    if (!items) abort();
    c->items = items;
    c->capacity = cap;
}

void ion_collection_push(Collection *c, uint64_t value, int heap) {
    reserve_one(c);
    retain(value, c->value);
    size_t i = c->count++;
    while (heap && i && less(value, c->items[(i - 1) / 2], c->value)) {
        c->items[i] = c->items[(i - 1) / 2];
        i = (i - 1) / 2;
    }
    c->items[i] = value;
}

typedef struct { Text *code, *message; uint64_t value; } CollectionResult;

static void read_value(CollectionResult *out, Collection *c, uint64_t value) {
    *out = (CollectionResult){.value = value};
    if (c->value == CELL_TEXT) pin(as_text(value));
}

void ion_collection_get(CollectionResult *out, Collection *c, uint64_t index) {
    if (index >= c->count) {
        *out = (CollectionResult){from("range"), from("Collection index out of range"), 0};
        return;
    }
    read_value(out, c, c->items[index]);
}

void ion_collection_set(Status *out, Collection *c, uint64_t index, uint64_t value) {
    *out = (Status){0};
    if (index >= c->count) {
        *out = (Status){from("range"), from("Collection index out of range")};
        return;
    }
    retain(value, c->value);
    drop(c->items[index], c->value);
    c->items[index] = value;
}

void ion_collection_insert(Status *out, Collection *c, uint64_t index, uint64_t value) {
    *out = (Status){0};
    if (index > c->count) {
        *out = (Status){from("range"), from("Collection index out of range")};
        return;
    }
    reserve_one(c);
    retain(value, c->value);
    memmove(c->items + index + 1, c->items + index, (c->count - index) * sizeof *c->items);
    c->items[index] = value;
    ++c->count;
}

void ion_collection_remove(CollectionResult *out, Collection *c, uint64_t index) {
    ion_collection_get(out, c, index);
    if (out->code) return;
    drop(out->value, c->value);
    --c->count;
    memmove(c->items + index, c->items + index + 1, (c->count - index) * sizeof *c->items);
}

void ion_collection_pop(CollectionResult *out, Collection *c, int heap) {
    ion_collection_get(out, c, heap ? 0 : c->count - 1);
    if (out->code) return;
    drop(out->value, c->value);
    uint64_t last = c->items[--c->count];
    if (!heap || !c->count) return;
    size_t i = 0;
    while (2 * i + 1 < c->count) {
        size_t child = 2 * i + 1;
        if (child + 1 < c->count && less(c->items[child + 1], c->items[child], c->value)) ++child;
        if (!less(c->items[child], last, c->value)) break;
        c->items[i] = c->items[child];
        i = child;
    }
    c->items[i] = last;
}

static uint64_t hash(uint64_t key, int kind) {
    if (kind == CELL_TEXT) {
        Text *s = as_text(key);
        key = UINT64_C(14695981039346656037);
        for (size_t i = 0; i < s->header.len; ++i)
            key = (key ^ s->bytes[i]) * UINT64_C(1099511628211);
    }
    key = (key ^ (key >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    key = (key ^ (key >> 27)) * UINT64_C(0x94d049bb133111eb);
    return key ^ (key >> 31);
}

static uint64_t *map_slot(Collection *c, uint64_t key) {
    size_t mask = c->capacity - 1;
    size_t pos = hash(key, c->key) & mask;
    for (;;) {
        uint64_t *slot = c->items + 3 * pos;
        if (!slot[0] || (c->key == CELL_TEXT ? !ion_compare(as_text(key), as_text(slot[1])) : key == slot[1]))
            return slot;
        pos = (pos + 1) & mask;
    }
}

int ion_map_has(Collection *c, uint64_t key) { return c->count && *map_slot(c, key); }

void ion_map_get(CollectionResult *out, Collection *c, uint64_t key) {
    if (!ion_map_has(c, key)) {
        *out = (CollectionResult){from("not_found"), from("Map key not found"), 0};
        return;
    }
    read_value(out, c, map_slot(c, key)[2]);
}

void ion_map_set(Collection *c, uint64_t key, uint64_t value) {
    if (c->count >= c->capacity / 2) {
        size_t cap = next_capacity(c, 3);
        uint64_t *old = c->items;
        size_t previous = c->capacity;
        c->items = calloc(cap * 3, sizeof *c->items);
        if (!c->items) abort();
        c->capacity = cap;
        for (size_t i = 0; i < previous; ++i) {
            uint64_t *entry = old + 3 * i;
            if (entry[0]) memcpy(map_slot(c, entry[1]), entry, 3 * sizeof *entry);
        }
        free(old);
    }
    uint64_t *slot = map_slot(c, key);
    retain(value, c->value);
    if (slot[0]) drop(slot[2], c->value);
    else {
        retain(key, c->key);
        slot[0] = 1;
        slot[1] = key;
        ++c->count;
    }
    slot[2] = value;
}

int ion_map_remove(Collection *c, uint64_t key) {
    if (!ion_map_has(c, key)) return 0;
    uint64_t *slot = map_slot(c, key);
    drop(slot[1], c->key);
    drop(slot[2], c->value);
    slot[0] = 0;
    --c->count;
    size_t mask = c->capacity - 1;
    size_t i = ((slot - c->items) / 3 + 1) & mask;
    while (c->items[3 * i]) {
        uint64_t *entry = c->items + 3 * i;
        entry[0] = 0;
        uint64_t *dest = map_slot(c, entry[1]);
        dest[0] = 1;
        dest[1] = entry[1];
        dest[2] = entry[2];
        i = (i + 1) & mask;
    }
    return 1;
}

/* The bootstrap SDK uses this ABI for process arguments. */
Strings *ion_args_new(void) { return ion_collection_new(0, CELL_TEXT); }
uint64_t ion_args_len(Strings *args) { return args->count; }
void ion_args_push(Strings *args, Text *value) {
    ion_collection_push(args, (uintptr_t)value, 0);
}
void ion_args_get(Read *out, Strings *args, uint64_t index) {
    CollectionResult r;
    ion_collection_get(&r, args, index);
    *out = (Read){r.code, r.message, as_text(r.value)};
}

Text *ion_array_join(Strings *list, Text *sep) {
    size_t size = 0;
    for (size_t i = 0; i < list->count; ++i) {
        if (i && sep->header.len > SIZE_MAX - size) abort();
        if (i) size += sep->header.len;
        if (as_text(list->items[i])->header.len > SIZE_MAX - size) abort();
        size += as_text(list->items[i])->header.len;
    }
    Text *out = text(size);
    unsigned char *p = out->bytes;
    for (size_t i = 0; i < list->count; ++i) {
        if (i) { memcpy(p, sep->bytes, sep->header.len); p += sep->header.len; }
        Text *item = as_text(list->items[i]);
        memcpy(p, item->bytes, item->header.len);
        p += item->header.len;
    }
    return out;
}

void ion_collection_peek(CollectionResult *out, Collection *c, int heap) {
    ion_collection_get(out, c, heap ? 0 : c->count - 1);
}
