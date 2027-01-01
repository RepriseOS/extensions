// SPDX-License-Identifier: GPL-3.0-only
#include "match.h"
#include "files.h"
#include "osos-2.0.5.h"
#include "row.h"
#include "song.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { MAC_TIME = 2082844800u, READS_MOST = 65536, PROOFS = 64 };

int songs_step(struct songs *s, uint32_t done, uint32_t songs)
{
    s->stopped |= !s->ended && s->host->step(s->host->handle, done, songs) != 0;
    return s->stopped;
}

/* ---- Memory ---- */

void *vector_add(struct songs *s, struct vector *v, uint32_t each, uint32_t count)
{
    if (count > v->most - v->count) {
        uint32_t most = v->most + v->most / 2 + count + 1024 / each;
        void *more = s->failed ? NULL : s->host->alloc(s->host->handle, most * each);
        if (!more) {
            s->failed = 1;
            return NULL;
        }
        if (v->items) {
            memcpy(more, v->items, v->count * each);
            s->host->release(s->host->handle, v->items);
        }
        v->items = more;
        v->most = most;
    }
    void *p = (char *)v->items + v->count * each;
    v->count += count;
    return p;
}

uint32_t text_add(struct songs *s, const char *text)
{
    uint32_t at = s->texts.count, n = (uint32_t)strlen(text) + 1;
    char *p = vector_add(s, &s->texts, 1, n);
    if (!p) {
        return 0;
    }
    memcpy(p, text, n);
    return at;
}

/* ---- Paths ---- */

static uint32_t next_char(const unsigned char **at)
{
    const unsigned char *p = *at;
    uint32_t c = *p++, more = c < 0xc0 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
    c &= more ? 0x3f >> more : 0xff;
    for (; more && (*p & 0xc0) == 0x80; more--) {
        c = c << 6 | (*p++ & 63);
    }
    *at = p;
    return c;
}

uint32_t utf8_put(char *out, uint32_t cp)
{
    uint32_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    for (uint32_t i = n - 1; i; i--) {
        out[i] = (char)(0x80 | (cp & 63));
        cp >>= 6;
    }
    out[0] = (char)(cp | (n == 1 ? 0 : n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0));
    return n;
}

void path_key(const char *path, struct path_key *k)
{
    const uint64_t seed = 0xcbf29ce484222325ull, prime = 0x100000001b3ull;
    const unsigned char *p = (const unsigned char *)path;
    uint64_t hash = seed;
    uint32_t exact = 0x811c9dc5, name = exact, waits = 0;
    k->folder = seed;
    k->parent = 0;
    for (int more = 1; more;) {
        const unsigned char *from = p;
        uint32_t c = *p ? next_char(&p) : 0;
        while (from < p) {
            exact = (exact ^ *from++) * 16777619;
        }
        if (waits && c >= 0x300 && c < 0x370) {
            uint32_t both = Unicode_ComposePair(waits, c);
            if (both) {
                waits = both;
                continue;
            }
        }
        if (waits) {
            waits = order_lower(waits);
            if (waits == '/') {
                k->folder = hash;
                k->parent = name;
                name = 0x811c9dc5;
            } else {
                name = (name ^ waits) * 16777619;
            }
            hash = (hash ^ waits) * prime;
        }
        waits = c;
        more = c != 0;
    }
    k->whole = hash;
    k->exact = exact;
    k->name = name;
}

uint8_t path_root(const char *path)
{
    static const char names[][11] = {"music/", "tv shows/", "playlists/"};
    for (uint8_t i = 0; i < 3; i++) {
        uint32_t n = 0;
        while (names[i][n] && order_lower((unsigned char)path[n]) == (unsigned char)names[i][n]) {
            n++;
        }
        if (!names[i][n]) {
            return i;
        }
    }
    return 3;
}

/* ---- Table ---- */

static uint64_t key_of(const struct songs *s, uint32_t slot)
{
    if (slot & TABLE_FILE) {
        return found_at(s, slot & ~TABLE_FILE)->key;
    }
    const struct known *k = known_at(s, slot);
    return k->state == KNOWN_MOVED ? found_at(s, k->file)->key : k->key;
}

uint32_t songs_find(const struct songs *s, uint64_t key)
{
    for (uint32_t i = (uint32_t)(key ^ key >> 32) & s->mask; s->table[i] != NONE; i = (i + 1) & s->mask) {
        if (key_of(s, s->table[i]) == key) {
            return s->table[i];
        }
    }
    return NONE;
}

static void insert(struct songs *s, uint32_t slot)
{
    uint64_t key = key_of(s, slot);
    uint32_t i = (uint32_t)(key ^ key >> 32) & s->mask;
    while (s->table[i] != NONE) {
        i = (i + 1) & s->mask;
    }
    s->table[i] = slot;
}

int songs_index(struct songs *s, int all)
{
    uint32_t size = 64;
    while (size < 2 * (s->known.count + (all ? s->found.count : 0))) {
        size *= 2;
    }
    if (!s->table || size != s->mask + 1) {
        if (s->table) {
            s->host->release(s->host->handle, s->table);
        }
        s->table = s->host->alloc(s->host->handle, size * 4);
        if (!s->table) {
            s->failed = 1;
            return 1;
        }
        s->mask = size - 1;
    }
    memset(s->table, 0xff, size * 4);
    for (uint32_t i = 0; i < s->known.count; i++) {
        if (!all || known_at(s, i)->place != NONE) {
            insert(s, i);
        }
    }
    for (uint32_t i = 0; all && i < s->found.count; i++) {
        if (found_at(s, i)->place != NONE) {
            insert(s, i | TABLE_FILE);
        }
    }
    return 0;
}

/* ---- The folders ---- */

struct listing {
    struct songs *s;
    struct folder *folder;
    char path[1024];
    uint32_t used;
    uint8_t root;
    int more;
};

/* A folder whose songs are a playlist, and its root. */
static int is_playlist(const char *path)
{
    if (path_root(path) == 2) {
        return 1;
    }
    return !path_root(path) && path_root(path + 6) == 2;
}

static uint32_t mixed(uint32_t hash, uint32_t value)
{
    hash = (hash ^ value) * 0x9e3779b1u;
    return hash ^ hash >> 15;
}

/* An ID keeps the root of its playlist in the last two bits. */
static uint32_t list_id(uint64_t key, uint8_t root, int file)
{
    uint32_t hash = mixed(mixed((uint32_t)key, (uint32_t)(key >> 32)), (uint32_t)file);
    return (hash & ~3u) | root;
}

static void add_list(struct listing *l, const char *path, const struct fat_entry *e)
{
    struct songs *s = l->s;
    struct path_key k;
    path_key(path, &k);
    uint32_t at = text_add(s, path);
    struct sync_list *list = vector_add(s, &s->lists, sizeof *list, 1);
    if (!list) {
        return;
    }
    *list = (struct sync_list){.id = list_id(k.whole, l->root, e != NULL),
                               .path = at,
                               .kind = e ? LIST_FILE : LIST_FOLDER,
                               .file = e != NULL,
                               .root = l->root,
                               .first = s->members.count,
                               .folder = l->folder->at,
                               .changed = l->folder->flags & TREE_CHANGED};
    /* The last bit says that an entry had no song. */
    list->stamp = (e ? mixed(mixed(k.exact, e->size), e->modified) : k.exact) | 2;
    list->stamp &= ~1u;
}

static void meet(struct listing *l, const struct fat_entry *e)
{
    struct songs *s = l->s;
    struct path_key k;
    path_key(l->path, &k);
    s->files[l->root]++;
    uint32_t slot = songs_find(s, k.whole), modified = e->modified + MAC_TIME;
    struct known *old = slot == NONE ? NULL : known_at(s, slot);
    if (l->folder->lists && l->used) {
        struct member *m = NULL;
        uint32_t name = text_add(s, e->name);
        if ((m = vector_add(s, &s->members, sizeof *m, 1))) {
            *m = (struct member){k.whole, name};
            ((struct sync_list *)s->lists.items)[l->more].items++;
        }
    }
    if (old && (!old->ours || old->state != KNOWN_WAITS)) {
        if (!old->ours) {
            old->state = KNOWN_SEEN;
        }
        return;
    }
    if (old && old->size == e->size && old->modified == modified && old->exact == k.exact) {
        old->state = KNOWN_SEEN;
        return;
    }
    if (s->found.count >= SONGS_MOST) {
        s->counts->why = "too many files";
        s->failed = 1;
        return;
    }
    uint32_t path = text_add(s, l->path), at = s->found.count;
    struct found *f = vector_add(s, &s->found, sizeof *f, 1);
    if (!f) {
        return;
    }
    *f = (struct found){.key = k.whole,
                        .path = path,
                        .size = e->size,
                        .modified = modified,
                        .name = k.name,
                        .parent = k.parent,
                        .place = NONE,
                        .folder = (uint32_t)(l->folder - (struct folder *)s->folders.items),
                        .root = l->root};
    if (old) {
        old->state = old->size == e->size && old->modified == modified ? KNOWN_MOVED : KNOWN_UPDATE;
        old->file = at;
        f->state = FOUND_TAKEN;
    }
}

/* The place of a name among those of a folder's picture, 0 for another. */
static uint8_t picture_rank(const char *name)
{
    static const char names[][9] = {"cover", "folder", "front", "albumart"},
                      ends[][6] = {".jpg", ".jpeg", ".png"};
    for (uint8_t i = 0; i < 12; i++) {
        const char *p = name;
        for (int part = 0; p && part < 2; part++) {
            const char *want = part ? ends[i % 3] : names[i / 3];
            for (; *want && p; want++) {
                p = order_lower((unsigned char)*p) == (unsigned char)*want ? p + 1 : NULL;
            }
        }
        if (p && !*p) {
            return i + 1;
        }
    }
    return 0;
}

static void meet_picture(struct listing *l, const struct fat_entry *e, uint8_t rank)
{
    struct folder *f = l->folder;
    if (!f->picture || rank < f->rank) {
        f->picture = text_add(l->s, l->path);
        f->picture_size = e->size;
        f->picture_time = e->modified;
        f->rank = rank;
    }
}

static int visit_picture(void *ctx, const struct fat_entry *e)
{
    struct listing *l = ctx;
    uint8_t rank = e->folder || e->foreign || tree_ignores(e) ? 0 : picture_rank(e->name);
    if (rank) {
        uint32_t length = (uint32_t)strlen(e->name);
        if (l->used + length < NAME_MOST) {
            memcpy(l->path + l->used, e->name, length + 1);
            meet_picture(l, e, rank);
        }
    }
    return l->s->failed;
}

int songs_picture(struct songs *s, struct folder *f)
{
    if (f->picture_listed) {
        return 0;
    }
    struct tree_folder t;
    struct listing l = {.s = s, .folder = f};
    if (!tree_folder(s->in->tree, f->at, &t) || t.flags & TREE_UNREAD ||
        !tree_path(s->in->tree, t.at, l.path, NAME_MOST)) {
        return 1;
    }
    l.used = (uint32_t)strlen(l.path);
    l.path[l.used++] = '/';
    struct fat_visitor visitor = {&l, visit_picture, NULL};
    if (s->in->reader->list(s->in->reader->handle, s->in->tree, t.at, t.cluster, &visitor) != FAT_OK) {
        f->picture = 0;
        return 1;
    }
    f->picture_listed = 1;
    return 0;
}

static int visit_entry(void *ctx, const struct fat_entry *e)
{
    struct listing *l = ctx;
    struct songs *s = l->s;
    if (e->folder || tree_ignores(e)) {
        return 0;
    }
    uint32_t length = (uint32_t)strlen(e->name);
    memcpy(l->path + l->used, e->name, length + 1);
    enum song_format format = e->foreign ? SONG_NONE : song_format(e->name);
    uint8_t rank = format == SONG_NONE && !e->foreign ? picture_rank(e->name) : 0;
    if (rank && l->used + length < NAME_MOST) {
        meet_picture(l, e, rank);
    } else if (e->foreign || (format == SONG_NONE && !tree_is_list(e->name))) {
        if (l->folder->flags & TREE_CHANGED) {
            s->host->note(s->host->handle, NOTE_IGNORED, l->path, e->foreign ? "file name" : "file type");
        }
    } else if (l->used + length >= NAME_MOST) {
        s->counts->skipped++;
        s->host->note(s->host->handle, NOTE_SKIPPED, l->path, "the path exceeds 255 bytes");
    } else if (format == SONG_NONE) {
        add_list(l, l->path, e);
    } else {
        meet(l, e);
    }
    return s->failed;
}

static struct folder *folder_of(const struct vector *folders, uint64_t key)
{
    struct folder *f = folders->items;
    uint32_t low = 0, high = folders->count;
    while (low < high) {
        uint32_t mid = (low + high) / 2;
        if (f[mid].key < key) {
            low = mid + 1;
        } else {
            high = mid;
        }
    }
    return low < folders->count && f[low].key == key ? f + low : NULL;
}

static void sift(struct folder *f, uint32_t root, uint32_t count)
{
    struct folder top = f[root];
    for (uint32_t child; (child = 2 * root + 1) < count; root = child) {
        child += child + 1 < count && f[child].key < f[child + 1].key;
        if (f[child].key <= top.key) {
            break;
        }
        f[root] = f[child];
    }
    f[root] = top;
}

static void sort_folders(struct vector *v)
{
    struct folder *f = v->items;
    for (uint32_t i = v->count / 2; i--;) {
        sift(f, i, v->count);
    }
    for (uint32_t n = v->count; n > 1; n--) {
        struct folder last = f[n - 1];
        f[n - 1] = f[0];
        f[0] = last;
        sift(f, 0, n - 1);
    }
}

static int collect_folders(struct songs *s, char *path, uint32_t size)
{
    struct vector *folders = &s->folders;
    struct tree_folder t;
    s->missing = 7;
    for (uint32_t at = 0; tree_folder(s->in->tree, at, &t); at = tree_next(s->in->tree, t.at)) {
        if (t.kind < TREE_MUSIC) {
            /* Another program wrote the library: it can hold anything. */
            s->replaced |= t.kind == TREE_DATABASE && t.flags & TREE_CHANGED;
            s->unread |= t.flags & TREE_UNREAD ? 1 : 0;
            continue;
        }
        if (!tree_path(s->in->tree, t.at, path, size)) {
            s->host->note(s->host->handle, NOTE_SKIPPED, "", "the path of a folder is too long");
            continue;
        }
        struct path_key k;
        path_key(path, &k);
        struct folder *f = vector_add(s, folders, sizeof *f, 1);
        if (!f) {
            return 1;
        }
        uint32_t n = (uint32_t)strlen(path);
        path[n] = '/';
        path[n + 1] = 0;
        uint8_t root = path_root(path);
        /* A folder below the one with the playlists. */
        int inside = root == 2 ? n > 9 : is_playlist(path) && n > 15;
        *f = (struct folder){
            .key = k.whole, .at = t.at, .flags = t.flags, .kind = t.kind, .lists = (uint8_t)inside};
        if (root < 3) {
            s->missing &= (uint8_t)~(1 << root);
        }
        if (t.flags & TREE_UNREAD) {
            s->unread = 1;
            path[n] = 0;
            s->host->note(s->host->handle, NOTE_LATER, path, "the folder cannot be read");
        }
    }
    for (uint32_t i = 0; i < folders->count && s->replaced; i++) {
        ((struct folder *)folders->items)[i].flags |= TREE_CHANGED;
    }
    sort_folders(folders);
    return 0;
}

static int list_folders(struct songs *s, struct listing *l)
{
    /* In the order of the tree, which is the order on the disk. */
    struct tree_folder t;
    struct fat_visitor visitor = {l, visit_entry, NULL};
    for (uint32_t at = 0; tree_folder(s->in->tree, at, &t); at = tree_next(s->in->tree, t.at)) {
        struct path_key k;
        if (t.kind < TREE_MUSIC || t.flags & TREE_UNREAD ||
            !tree_path(s->in->tree, t.at, l->path, sizeof l->path - FAT_NAME - 1)) {
            continue;
        }
        path_key(l->path, &k);
        l->folder = folder_of(&s->folders, k.whole);
        if (!l->folder->lists && !(l->folder->flags & (TREE_CHANGED | TREE_LISTS))) {
            continue;
        }
        l->used = (uint32_t)strlen(l->path);
        l->path[l->used] = '/';
        l->path[l->used + 1] = 0;
        l->root = path_root(l->path);
        uint32_t lists = s->lists.count;
        if (l->folder->lists) {
            l->path[l->used] = 0;
            add_list(l, l->path, NULL);
            l->path[l->used] = '/';
            l->more = (int)lists;
        }
        if (!(l->folder->flags & (TREE_CHANGED | TREE_LISTS))) {
            continue; /* its playlist is as it was */
        }
        l->used++;
        enum fat_result r =
            s->in->reader->list(s->in->reader->handle, s->in->tree, t.at, t.cluster, &visitor);
        if (s->failed || songs_step(s, 0, 0)) {
            return 1;
        }
        if (r != FAT_OK) {
            /* It was readable a moment ago. */
            s->counts->why = "a folder cannot be read";
            return 1;
        }
        l->folder->picture_listed = 1;
    }
    return 0;
}

/* ---- The old library ---- */

static int visit_row(void *ctx, const struct track *t)
{
    struct songs *s = ctx;
    struct path_key k;
    path_key(t->path, &k);
    struct known *old = vector_add(s, &s->known, sizeof *old, 1);
    if (!old) {
        return 1;
    }
    *old = (struct known){.key = k.whole,
                          .at = t->offset,
                          .id = t->id,
                          .size = t->size,
                          .modified = t->modified,
                          .exact = k.exact,
                          .name = k.name,
                          .parent = k.parent,
                          .persistent = {t->persistent[0], t->persistent[1]},
                          .mark = t->mark,
                          .file = NONE,
                          .place = NONE,
                          .folder = NONE,
                          .art = t->art,
                          .ours = t->ours && *t->path,
                          .root = path_root(t->path)};
    if (old->root == 3) {
        old->ours = 0;
        return songs_step(s, 0, 0);
    }
    const struct folder *f = folder_of(&s->folders, k.folder);
    old->folder = f ? (uint32_t)(f - (struct folder *)s->folders.items) : NONE;
    if (f && f->flags & TREE_UNREAD) {
        old->state = KNOWN_KEEP;
        old->hidden = 1;
    } else if (f) {
        old->state = f->flags & (TREE_CHANGED | TREE_LISTS) ? KNOWN_WAITS : KNOWN_KEEP;
    } else {
        old->state = s->missing >> old->root & 1 ? KNOWN_KEEP : KNOWN_LOST;
    }
    return songs_step(s, 0, 0);
}

/* ---- Moves ---- */

enum tier { BY_PARENT, BY_TIME, BY_LENGTH, BY_CONTENT };

/* What the tags of a song say. length: with the sample rate, 0 for not read. */
struct content {
    uint32_t length, tags;
};

struct trait {
    uint32_t name, parent, size, modified;
    struct content content;
};

static uint32_t trait_key(enum tier tier, const struct trait *t)
{
    uint32_t hash = mixed((uint32_t)tier + 1, t->size);
    if (tier == BY_CONTENT) {
        return t->content.tags ? mixed(hash, t->content.tags) | 1 : 0;
    }
    hash = mixed(hash, t->name);
    if (tier <= BY_TIME) {
        hash = mixed(hash, t->modified);
    }
    if (tier == BY_PARENT) {
        hash = mixed(hash, t->parent);
    }
    if (tier == BY_LENGTH) {
        if (!t->content.length) {
            return 0;
        }
        hash = mixed(hash, t->content.length);
    }
    return hash | 1;
}

struct pair {
    uint32_t key, song, file; /* song, file: NONE for none, MANY for several */
};

enum { MANY = 0xfffffffeu };

static struct pair *pair_of(struct pair *pairs, uint32_t mask, uint32_t key)
{
    uint32_t i = key * 0x9e3779b1u >> 7 & mask;
    while (pairs[i].key && pairs[i].key != key) {
        i = (i + 1) & mask;
    }
    pairs[i].key = key;
    return pairs + i;
}

/* Joins each lost song to the one file that looks like it. Two songs or two
 * files alike are left alone: a wrong pair would mix up their histories. */
static int join(struct songs *s, enum tier tier, const struct content *contents)
{
    uint32_t lost = 0, files = 0, size = 64;
    for (uint32_t i = 0; i < s->known.count; i++) {
        lost += known_at(s, i)->state == KNOWN_LOST;
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        files += found_at(s, i)->state == FOUND_NEW;
    }
    if (!lost || !files) {
        return 0;
    }
    while (size < 2 * (lost + files)) {
        size *= 2;
    }
    struct pair *pairs = s->host->alloc(s->host->handle, size * sizeof *pairs);
    if (!pairs) {
        s->failed = 1;
        return 1;
    }
    for (uint32_t i = 0; i < size; i++) {
        pairs[i] = (struct pair){0, NONE, NONE};
    }
    for (uint32_t i = 0; i < s->known.count; i++) {
        const struct known *k = known_at(s, i);
        struct trait t = {k->name, k->parent, k->size, k->modified,
                          contents ? contents[i] : (struct content){0, 0}};
        uint32_t key = k->state == KNOWN_LOST ? trait_key(tier, &t) : 0;
        if (key) {
            struct pair *p = pair_of(pairs, size - 1, key);
            p->song = p->song == NONE ? i : MANY;
        }
    }
    for (uint32_t i = 0; i < s->found.count; i++) {
        const struct found *f = found_at(s, i);
        struct trait t = {f->name, f->parent, f->size, f->modified, {f->length, f->content}};
        uint32_t key = f->state == FOUND_NEW ? trait_key(tier, &t) : 0;
        if (key) {
            struct pair *p = pair_of(pairs, size - 1, key);
            p->file = p->file == NONE ? i : MANY;
        }
    }
    for (uint32_t i = 0; i < size; i++) {
        if (pairs[i].key && pairs[i].song < MANY && pairs[i].file < MANY) {
            struct known *k = known_at(s, pairs[i].song);
            struct found *f = found_at(s, pairs[i].file);
            k->state = k->modified == f->modified ? KNOWN_MOVED : KNOWN_UPDATE;
            k->file = pairs[i].file;
            f->state = FOUND_TAKEN;
        }
    }
    s->host->release(s->host->handle, pairs);
    return 0;
}

/* What the tags say, from the row they make. */
static struct content content_of(const unsigned char *row, uint32_t bytes)
{
    uint32_t hash = mixed(7, word(row + 0x28)), known = 0;
    int untitled = word(row + 0x25c) & MARK_NO_TITLE;
    for (uint32_t at = word(row + 4); at + 40 <= bytes; at += word(row + at + 8)) {
        uint32_t kind = word(row + at + 12), n = word(row + at + 8);
        if (n < 40 || n > bytes - at) {
            break;
        }
        if ((kind == 1 && !untitled) || kind == 3 || kind == 4) {
            for (uint32_t i = 40; i < n; i++) {
                hash = (hash ^ row[at + i]) * 16777619;
            }
            hash = mixed(hash, kind);
            known = 1;
        }
    }
    return (struct content){mixed(word(row + 0x28), word(row + 0x3c)) | 1, known ? hash | 1 : 0};
}

enum tags_result song_build(struct songs *s, const char *path, struct row_file *f, uint32_t *bytes,
                            song_visit visit, void *context)
{
    enum tags_result r = s->host->song(s->host->handle, path, s->tags, visit, context);
    if (r != TAGS_OK) {
        return r;
    }
    f->path = path;
    f->type = song_file_type(path);
    f->extension = song_format(path) == SONG_CODEC;
    if (path_root(path) == 1) {
        row_episode(path, s->tags);
    }
    *bytes = row_build(s->row, f, s->tags);
    if (!*bytes) {
        s->tags->why = "the path does not fit";
        return TAGS_REFUSED;
    }
    return TAGS_OK;
}

/* Reads the files that have the size of a lost song. */
static int join_by_content(struct songs *s, struct cursor *c)
{
    uint32_t lost = 0, wanted = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        lost += known_at(s, i)->state == KNOWN_LOST;
    }
    if (!lost) {
        return 0;
    }
    /* Their sizes first, then what their tags say. */
    struct content *contents = s->host->alloc(s->host->handle, s->known.count * sizeof *contents + lost * 4);
    if (!contents) {
        s->failed = 1;
        return 1;
    }
    uint32_t *sizes = (uint32_t *)(contents + s->known.count);
    memset(contents, 0, s->known.count * sizeof *contents);
    lost = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        if (known_at(s, i)->state == KNOWN_LOST) {
            sizes[lost++] = known_at(s, i)->size;
        }
    }
    for (uint32_t i = 0; i < s->found.count && !s->failed; i++) {
        struct found *f = found_at(s, i);
        uint32_t j = 0;
        while (j < lost && sizes[j] != f->size) {
            j++;
        }
        if (f->state != FOUND_NEW || j == lost) {
            continue;
        }
        struct row_file file = {.modified = f->modified, .size = f->size};
        uint32_t bytes;
        enum tags_result r = song_build(s, text_at(s, f->path), &file, &bytes, NULL, NULL);
        if (r == TAGS_OK) {
            struct content content = content_of(s->row, bytes);
            f->length = content.length;
            f->content = content.tags;
            wanted = 1;
        } else {
            f->state = r == TAGS_IO ? FOUND_UNREAD : FOUND_BAD;
            s->counts->skipped++;
            s->counts->again |= r == TAGS_IO;
            s->host->note(s->host->handle, r == TAGS_IO ? NOTE_LATER : NOTE_SKIPPED, text_at(s, f->path),
                          r == TAGS_IO ? "the file cannot be read" : s->tags->why);
        }
        if (songs_step(s, 0, 0)) {
            s->failed = 1;
        }
    }
    for (uint32_t i = 0; i < s->known.count && wanted && !s->failed; i++) {
        const struct known *k = known_at(s, i);
        struct record row;
        const unsigned char *p;
        if (k->state == KNOWN_LOST && record_open(c, k->at, c->file.size, "mhit", ROW_KNOWN, &row) &&
            (p = record_view(c, k->at, row.end - k->at, c->file.size))) {
            contents[i] = content_of(p, row.end - k->at);
        }
    }
    int failed = s->failed || (wanted && (join(s, BY_LENGTH, contents) || join(s, BY_CONTENT, contents)));
    s->host->release(s->host->handle, contents);
    return failed;
}

/* ---- Marks from the backup ---- */

struct backup {
    struct songs *s;
    uint32_t next, lent;
};

static int visit_backup(void *ctx, const struct track *t)
{
    struct backup *b = ctx;
    struct songs *s = b->s;
    /* The rows of both are in the same order mostly. */
    for (uint32_t i = 0; t->ours && i < s->known.count; i++) {
        struct known *k = known_at(s, (b->next + i) % s->known.count);
        if (k->persistent[0] == t->persistent[0] && k->persistent[1] == t->persistent[1]) {
            if (!k->ours && k->state == KNOWN_LOST) {
                k->mark = t->mark;
                k->sound = t->sound;
                k->lent = 1;
                b->lent++;
            }
            b->next += i + 1;
            break;
        }
    }
    return 0;
}

/* A program that rewrites the library can drop the marks. The last backup of
 * the same library proves which songs were ours. */
static void borrow_marks(struct songs *s, const struct cursor *old, struct track *row)
{
    struct disk_file file;
    struct library lib;
    unsigned char *block = s->host->alloc(s->host->handle, READS_MOST);
    if (!block || disk_open(&file, library_paths[FILE_OLD]) != OPENED) {
        if (block) {
            s->host->release(s->host->handle, block);
        }
        return;
    }
    struct cursor c = {.file = disk_source(&file), .block = block, .room = READS_MOST};
    unsigned char id[2][8] = {{1}, {2}};
    struct backup b = {.s = s};
    if (library_open(&c, &lib) == COMPLETE && !c.file.read(c.file.handle, 0x18, id[0], 8) &&
        !old->file.read(old->file.handle, 0x18, id[1], 8) && !memcmp(id[0], id[1], 8)) {
        for (uint32_t i = 0; i < lib.count; i++) {
            const struct section *part = &lib.sections[i];
            if (part->kind == SECTION_SONGS &&
                catalog_read(&c, part->at + word(record_view(&c, part->at, 8, part->end) + 4), part->end, row,
                             visit_backup, &b) != COMPLETE) {
                for (uint32_t j = 0; j < s->known.count; j++) {
                    known_at(s, j)->lent = 0;
                }
            }
        }
    }
    disk_close(&file);
    s->host->release(s->host->handle, block);
}

/* A new file can be a song that left a folder nobody could read. Imported as a
 * new song it would lose its history. */
static void wait_for_unread(struct songs *s)
{
    for (uint32_t i = 0; i < s->found.count; i++) {
        struct found *f = found_at(s, i);
        for (uint32_t j = 0; j < s->known.count && f->state == FOUND_NEW; j++) {
            const struct known *k = known_at(s, j);
            if (k->hidden && k->ours && k->size == f->size) {
                f->state = FOUND_UNREAD;
                s->counts->skipped++;
                s->counts->again = 1;
                s->host->note(s->host->handle, NOTE_LATER, text_at(s, f->path),
                              "it can come from an unread folder");
            }
        }
    }
}

/* ---- All of it ---- */

/* The folders say that these files are gone. A look at each proves that they
 * were read right. */
static int prove(struct songs *s, struct cursor *c, struct track *row, uint32_t tries);

static enum result match(struct songs *s, struct cursor *c, const struct section *part, struct listing *l,
                         struct track *row)
{
    text_add(s, "");
    if (collect_folders(s, l->path, sizeof l->path - FAT_NAME - 1)) {
        return IO_ERROR;
    }
    if (part) {
        const unsigned char *p = record_view(c, part->at, 8, part->end);
        if (!p) {
            return c->error;
        }
        enum result result = catalog_read(c, part->at + word(p + 4), part->end, row, visit_row, s);
        if (result != COMPLETE) {
            return result;
        }
    }
    l->s = s;
    if (songs_index(s, 0) || list_folders(s, l)) {
        return IO_ERROR;
    }
    uint32_t strangers = 0;
    for (uint32_t i = 0; i < s->known.count; i++) {
        struct known *k = known_at(s, i);
        if (k->state == KNOWN_WAITS) {
            k->state = KNOWN_LOST;
        }
        strangers += !k->ours && k->state == KNOWN_LOST;
    }
    if (strangers && s->found.count) {
        borrow_marks(s, c, row);
    }
    for (uint32_t i = 0; i < s->known.count; i++) {
        struct known *k = known_at(s, i);
        if (!k->ours && k->state == KNOWN_LOST && !k->lent) {
            k->state = KNOWN_KEEP;
            s->counts->foreign++;
        }
    }
    if (s->unread) {
        wait_for_unread(s);
    }
    if (join(s, BY_PARENT, NULL) || join(s, BY_TIME, NULL) || join_by_content(s, c)) {
        return IO_ERROR;
    }
    for (uint32_t i = 0; i < s->known.count; i++) {
        struct known *k = known_at(s, i);
        if (k->state != KNOWN_LOST) {
            continue;
        }
        /* It can be in a folder or a file that nobody could read. */
        int waits = s->unread || k->lent;
        for (uint32_t j = 0; j < s->found.count && !waits; j++) {
            const struct found *f = found_at(s, j);
            waits = f->state == FOUND_UNREAD && f->size == k->size;
        }
        k->state = waits ? KNOWN_KEEP : KNOWN_REMOVED;
        /* Its folder would count as done otherwise. */
        s->counts->again |= waits && !k->lent;
        s->counts->foreign += k->lent;
    }
    return prove(s, c, row, PROOFS) ? IO_ERROR : COMPLETE;
}

struct proof {
    struct songs *s;
    int there;
};

static int visit_proof(void *ctx, const struct track *t)
{
    struct proof *p = ctx;
    struct disk_file file;
    char path[NAME_MOST + 2] = "/";
    if (strlen(t->path) >= NAME_MOST) {
        return 1;
    }
    memcpy(path + 1, t->path, strlen(t->path) + 1);
    enum opened there = disk_open(&file, path);
    disk_close(&file);
    if (there == OPEN_MISSING) {
        return 1;
    }
    p->there = 1;
    p->s->host->note(p->s->host->handle, NOTE_LATER, t->path, "cannot confirm that the file is gone");
    return 1;
}

static int prove(struct songs *s, struct cursor *c, struct track *row, uint32_t tries)
{
    struct proof p = {s, 0};
    for (uint32_t i = 0; i < s->known.count && tries; i++) {
        const struct known *k = known_at(s, i);
        if (k->state != KNOWN_REMOVED) {
            continue;
        }
        tries--;
        catalog_row(c, k->at, row, visit_proof, &p);
        if (c->error == IO_ERROR || p.there) {
            s->counts->why = p.there ? "the folders are not as listed" : "the library cannot be read";
            return 1;
        }
    }
    return 0;
}

enum result songs_match(struct songs *s, struct cursor *c, const struct section *part)
{
    struct listing *l = s->host->alloc(s->host->handle, sizeof *l);
    struct track *row = s->host->alloc(s->host->handle, sizeof *row);
    enum result r = IO_ERROR;
    if (l && row) {
        memset(l, 0, sizeof *l);
        r = match(s, c, part, l, row);
    } else {
        s->failed = 1;
    }
    void *used[] = {l, row};
    for (int i = 0; i < 2; i++) {
        if (used[i]) {
            s->host->release(s->host->handle, used[i]);
        }
    }
    return r;
}
