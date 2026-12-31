// SPDX-License-Identifier: GPL-3.0-only
#include "tree.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

/* A folder is a header followed by items up to its length. */
enum { LENGTH, CLUSTER, NAMED_BY, KIND, PRINT, PATH = PRINT + 2, HEADER = PATH + 2 };

/* An item: its tag, then the sectors the folder owns or a folder in it. */
enum { OWNS = 1, HOLDS = 2 };

enum { SECTOR = 1, SECTORS, OWNS_WORDS };

enum { AT = 1, SORT, NODE, OWNER, NAME, HOLDS_WORDS = NAME };

static uint64_t mix(uint64_t hash, const void *data, uint32_t n)
{
    const unsigned char *p = data;
    while (n--) {
        hash = (hash ^ *p++) * 0x100000001b3ull;
    }
    return hash;
}

static const uint64_t SEED = 0xcbf29ce484222325ull;

uint64_t tree_hash(const char *path)
{
    return mix(SEED, path, (uint32_t)strlen(path));
}

static uint64_t get64(const uint32_t *p)
{
    return p[0] | (uint64_t)p[1] << 32;
}

static void put64(uint32_t *p, uint64_t value)
{
    p[0] = (uint32_t)value;
    p[1] = (uint32_t)(value >> 32);
}

static uint32_t item_words(uint32_t tag)
{
    return (tag & 0xff) == OWNS ? OWNS_WORDS : HOLDS_WORDS + (tag >> 8) / 4 + 1;
}

static const char *item_name(const uint32_t *item)
{
    return (const char *)(item + NAME);
}

static int same_name(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned x = (unsigned char)*a, y = (unsigned char)*b;
        x += x >= 'A' && x <= 'Z' ? 32 : 0;
        y += y >= 'A' && y <= 'Z' ? 32 : 0;
        if (x != y || !x) {
            return x == y;
        }
    }
}

int tree_ignores(const struct fat_entry *e)
{
    return e->name[0] == '.';
}

int tree_is_list(const char *name)
{
    const char *end = "";
    for (; *name; name++) {
        end = *name == '.' ? name + 1 : end;
    }
    return same_name(end, "m3u") || same_name(end, "m3u8");
}

/* The kind of a folder's folder, 0 for one that does not count. */
static uint32_t kind_of(uint32_t parent, const char *name)
{
    switch (parent) {
    case TREE_VOLUME:
        return same_name(name, "Music")          ? TREE_MUSIC
               : same_name(name, "TV Shows")     ? TREE_SHOWS
               : same_name(name, "Playlists")    ? TREE_PLAYLISTS
               : same_name(name, "iPod_Control") ? TREE_CONTROL
                                                 : 0;
    case TREE_CONTROL:
        return same_name(name, "iTunes") ? TREE_DATABASE : 0;
    case TREE_DATABASE:
        return 0;
    default:
        return parent;
    }
}

struct build {
    struct tree *t;
    uint32_t node, waiting; /* waiting: folders to list, two words each from the end */
    uint64_t print;
    uint8_t lists;
    uint8_t commits; /* unread folders are copied */
    int full;
};

static uint32_t *append(struct build *b, uint32_t words)
{
    struct tree *t = b->t;
    if (words > t->capacity - t->used - b->waiting * 2) {
        b->full = 1;
        return NULL;
    }
    uint32_t *p = t->words + t->used;
    t->used += words;
    return p;
}

static int owns(void *ctx, uint32_t sector, uint32_t count)
{
    uint32_t *p = append(ctx, OWNS_WORDS);
    if (!p) {
        return 1;
    }
    p[0] = OWNS;
    p[SECTOR] = sector;
    p[SECTORS] = count;
    return 0;
}

static int entry(void *ctx, const struct fat_entry *e)
{
    struct build *b = ctx;
    uint32_t parent = b->t->words[b->node + KIND] & 0xff;
    uint32_t kind = e->folder && !e->foreign ? kind_of(parent, e->name) : 0;
    if (tree_ignores(e) || (parent <= TREE_DATABASE && !kind &&
                            (parent != TREE_DATABASE || e->folder || !same_name(e->name, "iTunesDB")))) {
        return 0;
    }
    /* The time of a folder says nothing: its own listing does. */
    uint32_t facts[] = {e->cluster, e->folder ? 0 : e->size, e->folder ? 0 : e->modified,
                        e->folder | (uint32_t)e->hidden << 1};
    uint32_t length = (uint32_t)strlen(e->name);
    b->print = mix(mix(b->print, facts, sizeof facts), e->name, length + 1);
    if (!kind) {
        b->lists |= !e->folder && tree_is_list(e->name) ? TREE_LISTS : 0;
        return 0;
    }
    uint32_t *p = append(b, HOLDS_WORDS + length / 4 + 1);
    if (!p) {
        return 1;
    }
    p[HOLDS_WORDS + length / 4] = 0;
    p[0] = HOLDS | length << 8;
    p[AT] = e->cluster;
    p[SORT] = kind;
    p[NODE] = 0;
    p[OWNER] = b->node;
    memcpy(p + NAME, e->name, length + 1);
    return 0;
}

static int touched(const struct tree *t, uint32_t node, const struct writes *w)
{
    const uint32_t *n = t->words + node;
    if (!w || (n[KIND] >> 8) & TREE_UNREAD) {
        return 1;
    }
    for (uint32_t i = HEADER; i < n[LENGTH]; i += item_words(n[i])) {
        if (n[i] == OWNS && writes_touch(w, n[i + SECTOR], n[i + SECTORS])) {
            return 1;
        }
    }
    return 0;
}

int tree_untouched(const struct tree *t, const struct writes *w)
{
    for (uint32_t at = 1; at < t->used; at += t->words[at + LENGTH]) {
        if (touched(t, at, w)) {
            return 0;
        }
    }
    return t->used > 1;
}

/* The old tree's record of a folder that old_parent still held. */
static uint32_t old_node(const struct tree *old, uint32_t old_parent, const uint32_t *item)
{
    if (!old_parent) {
        return 0;
    }
    const uint32_t *n = old->words + old_parent;
    for (uint32_t i = HEADER; i < n[LENGTH]; i += item_words(n[i])) {
        if ((n[i] & 0xff) == HOLDS && n[i + AT] == item[AT] && n[i + SORT] == item[SORT]) {
            return n[i + NODE];
        }
    }
    return 0;
}

/* A damaged volume can hold a folder inside itself. */
static int circular(const struct tree *t, uint32_t item)
{
    uint32_t cluster = t->words[item + AT];
    while (item) {
        const uint32_t *n = t->words + t->words[item + OWNER];
        if (n[CLUSTER] == cluster) {
            return 1;
        }
        item = n[NAMED_BY];
    }
    return 0;
}

static uint64_t path_hash(const struct tree *t, uint32_t item)
{
    const uint32_t *parent = t->words + t->words[item + OWNER];
    const char *name = item_name(t->words + item);
    uint64_t hash = parent[NAMED_BY] ? mix(get64(parent + PATH), "/", 1) : SEED;
    return mix(hash, name, (uint32_t)strlen(name));
}

/* Adds one folder: a copy of its old record, or a new listing. */
static enum tree_result add(struct build *b, const struct tree_reader *v, uint32_t item, uint32_t cluster,
                            uint32_t kind, const struct tree *old, uint32_t was, const struct writes *w)
{
    struct tree *t = b->t;
    uint32_t node = b->node = t->used, flags = 0;
    int unread = b->commits && was && (old->words[was + KIND] >> 8) & TREE_UNREAD;
    if (was && (unread || !touched(old, was, w))) {
        uint32_t words = old->words[was + LENGTH];
        uint32_t *n = append(b, words);
        if (!n) {
            return TREE_FULL;
        }
        memcpy(n, old->words + was, words * 4);
        flags = (n[KIND] >> 8) & (TREE_LISTS | TREE_UNREAD);
        t->unread += unread;
        for (uint32_t i = HEADER; i < words; i += item_words(n[i])) {
            if ((n[i] & 0xff) == HOLDS) {
                n[i + NODE] = 0;
                n[i + OWNER] = node;
            }
        }
    } else {
        uint32_t *n = append(b, HEADER);
        if (!n) {
            return TREE_FULL;
        }
        n[CLUSTER] = cluster;
        n[KIND] = kind;
        b->print = SEED;
        b->lists = 0;
        struct fat_visitor visitor = {b, entry, owns};
        n[NAMED_BY] = item;
        enum fat_result result =
            item && circular(t, item) ? FAT_DAMAGED : v->list(v->handle, t, node, cluster, &visitor);
        flags = b->lists;
        if (b->full) {
            return TREE_FULL;
        }
        if (result == FAT_STOPPED) {
            return TREE_STOPPED;
        }
        if (result != FAT_OK) {
            if (!item) {
                return TREE_FAILED;
            }
            t->used = node + HEADER;
            b->print = 0;
            flags = TREE_UNREAD;
            t->unread++;
        }
        n[LENGTH] = t->used - node;
        put64(n + PRINT, b->print);
        t->listed++;
    }
    uint32_t *n = t->words + node;
    n[NAMED_BY] = item;
    if (item) {
        t->words[item + NODE] = node;
    }
    put64(n + PATH, item ? path_hash(t, item) : SEED);
    if (!was || get64(n + PRINT) != get64(old->words + was + PRINT) ||
        get64(n + PATH) != get64(old->words + was + PATH)) {
        flags |= TREE_CHANGED;
        t->changed++;
    }
    n[KIND] = kind | flags << 8;
    t->folders++;
    uint32_t *top = t->words + t->capacity;
    for (uint32_t i = HEADER; i < n[LENGTH]; i += item_words(n[i])) {
        if ((n[i] & 0xff) != HOLDS) {
            continue;
        }
        if (t->capacity - t->used - b->waiting * 2 < 2) {
            return TREE_FULL;
        }
        b->waiting++;
        top[-2 * (int32_t)b->waiting] = node + i;
        top[-2 * (int32_t)b->waiting + 1] = old_node(old, was, n + i);
    }
    return TREE_OK;
}

/* Takes the folder that lies closest ahead on the disk, or else the first. */
static void nearest(struct build *b, uint32_t after, uint32_t *item, uint32_t *was)
{
    const struct tree *t = b->t;
    uint32_t *last = t->words + t->capacity - 2 * b->waiting, *best = last, least = UINT32_MAX;
    for (uint32_t *p = last; p < t->words + t->capacity; p += 2) {
        uint32_t ahead = t->words[p[0] + AT] - after;
        if (ahead < least) {
            least = ahead;
            best = p;
        }
    }
    *item = best[0];
    *was = best[1];
    best[0] = last[0];
    best[1] = last[1];
    b->waiting--;
}

static enum fat_result list_cluster(void *handle, const struct tree *t, uint32_t at, uint32_t cluster,
                                    const struct fat_visitor *visitor)
{
    (void)t, (void)at;
    return fat_list(handle, cluster, visitor);
}

struct tree_reader tree_volume(struct fat_volume *v)
{
    return (struct tree_reader){v, v->root, list_cluster};
}

static enum tree_result build(struct tree *t, const struct tree_reader *v, const struct tree *old,
                              const struct writes *w, int commits)
{
    struct build b = {.t = t, .commits = (uint8_t)commits};
    t->used = 1;
    t->folders = t->changed = t->unread = t->listed = 0;
    if (t->capacity < 1 + HEADER) {
        return TREE_FULL;
    }
    t->words[0] = 0;
    uint32_t was = old && old->used > 1 && old->words[1 + CLUSTER] == v->root ? 1 : 0;
    enum tree_result result = add(&b, v, 0, v->root, TREE_VOLUME, old, was, w);
    uint32_t after = 0;
    while (result == TREE_OK && b.waiting) {
        uint32_t item;
        nearest(&b, after, &item, &was);
        after = t->words[item + AT];
        result = add(&b, v, item, after, t->words[item + SORT], old, was, w);
    }
    return result;
}

enum tree_result tree_build(struct tree *t, const struct tree_reader *v, const struct tree *old,
                            const struct writes *w)
{
    return build(t, v, old, w, 0);
}

enum tree_result tree_commit(struct tree *to, const struct tree_reader *v, struct tree *from)
{
    struct writes library = {0};
    tree_settle(from);
    for (uint32_t at = 1; at < from->used; at += from->words[at + LENGTH]) {
        const uint32_t *n = from->words + at;
        for (uint32_t i = HEADER; i < n[LENGTH] && (n[KIND] & 0xff) == TREE_DATABASE; i += item_words(n[i])) {
            if (n[i] == OWNS) {
                writes_add(&library, n[i + SECTOR], n[i + SECTORS]);
            }
        }
    }
    enum tree_result result = build(to, v, from, &library, 1);
    tree_settle(to);
    return result;
}

void tree_settle(struct tree *t)
{
    for (uint32_t at = 1; at < t->used; at = tree_next(t, at)) {
        t->words[at + KIND] &= ~((uint32_t)TREE_CHANGED << 8);
    }
    t->changed = 0;
}

uint32_t tree_next(const struct tree *t, uint32_t at)
{
    return at + t->words[at + LENGTH];
}

int tree_folder(const struct tree *t, uint32_t at, struct tree_folder *f)
{
    at = at ? at : 1;
    if (at >= t->used) {
        return 0;
    }
    const uint32_t *n = t->words + at;
    f->at = at;
    f->cluster = n[CLUSTER];
    f->parent = n[NAMED_BY] ? t->words[n[NAMED_BY] + OWNER] : 0;
    f->kind = (uint8_t)n[KIND];
    f->flags = (uint8_t)(n[KIND] >> 8);
    f->path = get64(n + PATH);
    return 1;
}

int tree_path(const struct tree *t, uint32_t at, char *out, uint32_t size)
{
    uint32_t end = 0;
    for (uint32_t i = t->words[at + NAMED_BY]; i; i = t->words[t->words[i + OWNER] + NAMED_BY]) {
        end += (t->words[i] >> 8) + 1;
    }
    if (!size || end > size) {
        return 0;
    }
    out[end ? end - 1 : 0] = 0;
    for (uint32_t i = t->words[at + NAMED_BY]; i; i = t->words[t->words[i + OWNER] + NAMED_BY]) {
        uint32_t length = t->words[i] >> 8;
        end -= length + 1;
        memcpy(out + end, item_name(t->words + i), length);
        if (end) {
            out[end - 1] = '/';
        }
    }
    return 1;
}

int tree_valid(struct tree *t)
{
    t->folders = t->changed = t->unread = t->listed = 0;
    if (t->used < 2 || t->used > t->capacity || t->words[0]) {
        return 0;
    }
    uint32_t named = 0;
    for (uint32_t at = 1; at < t->used; at += t->words[at + LENGTH]) {
        const uint32_t *n = t->words + at;
        uint32_t left = t->used - at;
        if (left < HEADER || n[LENGTH] < HEADER || n[LENGTH] > left) {
            return 0;
        }
        /* Every folder but the first was named by an earlier one, which points back. */
        uint32_t by = n[NAMED_BY];
        if ((at == 1) != !by || by >= at || (by && t->words[by + NODE] != at)) {
            return 0;
        }
        for (uint32_t i = HEADER; i < n[LENGTH]; i += item_words(n[i])) {
            uint32_t tag = n[i] & 0xff, room = n[LENGTH] - i;
            if ((tag != OWNS && tag != HOLDS) || (tag == OWNS && n[i] != OWNS) || item_words(n[i]) > room) {
                return 0;
            }
            if (tag == OWNS) {
                continue;
            }
            uint32_t node = n[i + NODE], length = n[i] >> 8;
            const char *name = item_name(n + i);
            if (n[i + OWNER] != at || node <= at || node >= t->used || t->used - node < HEADER ||
                t->words[node + NAMED_BY] != at + i || name[length / 4 * 4 + 3] || strlen(name) != length) {
                return 0;
            }
            named++;
        }
        t->folders++;
        t->unread += ((n[KIND] >> 8) & TREE_UNREAD) != 0;
    }
    return named + 1 == t->folders;
}
