// SPDX-License-Identifier: GPL-3.0-only
#include "lists.h"
#include "files.h"
#ifdef __arm__
#include "rv_libc.h"
#else
#include <string.h>
#endif

enum { LINE = 2048, CHUNK = 16384 };

static uint32_t name_hash(const char *name)
{
    struct path_key k;
    path_key(name, &k);
    return k.name;
}

/* ---- The old library ---- */

static uint32_t name_of(struct cursor *c, uint32_t at, uint32_t end, uint32_t fields)
{
    struct record field;
    char name[1024];
    for (uint32_t i = 0; i < fields; i++, at = field.end) {
        if (!record_open(c, at, end, "mhod", 16, &field)) {
            return 0;
        }
        const unsigned char *p = field.kind == 1 ? record_view(c, field.body, 16, field.end) : NULL;
        uint32_t bytes = p ? word(p + 4) : 0, used = 0;
        p = bytes && bytes <= 1024 ? record_view(c, field.body + 16, bytes, field.end) : NULL;
        if (!p) {
            continue;
        }
        for (uint32_t j = 0; j + 1 < bytes && used < sizeof name - 4; j += 2) {
            uint32_t cp = p[j] | (uint32_t)p[j + 1] << 8;
            if (cp >= 0xd800 && cp < 0xdc00 && j + 3 < bytes) {
                j += 2;
                cp = 0x10000 + ((cp - 0xd800) << 10) + ((p[j] | (uint32_t)p[j + 1] << 8) - 0xdc00);
            }
            used += utf8_put(name + used, cp);
        }
        name[used] = 0;
        return name_hash(name);
    }
    return 0;
}

enum result playlists_read(struct playlists *l, struct cursor *c, const struct library *lib)
{
    const struct section *part = NULL;
    for (uint32_t i = 0; i < lib->count; i++) {
        if (lib->sections[i].kind == SECTION_LISTS || (lib->sections[i].kind == SECTION_PODCASTS && !part)) {
            part = &lib->sections[i];
        }
    }
    if (!part) {
        return COMPLETE;
    }
    c->error = INVALID;
    const unsigned char *p = record_view(c, part->at, 8, part->end);
    uint32_t at = p ? part->at + word(p + 4) : 0;
    p = p ? record_view(c, at, 12, part->end) : NULL;
    if (!p || memcmp(p, "mhlp", 4)) {
        return c->error;
    }
    uint32_t count = word(p + 8);
    at += word(p + 4);
    for (uint32_t i = 0; i < count; i++) {
        struct record row;
        p = record_open(c, at, part->end, "mhyp", 48, &row);
        if (!p) {
            return c->error;
        }
        if (i && list_is_ours(p)) {
            struct old_list *old = vector_add(l->s, &l->old, sizeof *old, 1);
            if (!old) {
                return IO_ERROR;
            }
            *old = (struct old_list){.id = word(p + 28), .stamp = word(p + 24), .items = word(p + 16)};
            old->name = name_of(c, row.body, row.end, word(p + 12));
        }
        at = row.end;
    }
    return COMPLETE;
}

static struct old_list *old_at(const struct playlists *l, uint32_t i)
{
    return (struct old_list *)l->old.items + i;
}

static struct old_list *find_old(const struct playlists *l, uint32_t id)
{
    for (uint32_t i = 0; i < l->old.count; i++) {
        if (old_at(l, i)->id == id) {
            return old_at(l, i);
        }
    }
    return NULL;
}

/* A playlist that moved, or one of Folder Sync 0.1. */
static struct old_list *find_name(const struct playlists *l, uint32_t name)
{
    for (uint32_t i = 0; i < l->old.count; i++) {
        struct old_list *old = old_at(l, i);
        if (!old->claimed && old->name == name) {
            return old;
        }
    }
    return NULL;
}

/* ---- An entry ---- */

/* Joins base and path without "." and "..". 0 when it leaves the volume. */
static int normal(char *out, uint32_t room, const char *base, const char *path)
{
    uint32_t used = (uint32_t)strlen(base);
    if (used >= room) {
        return 0;
    }
    memcpy(out, base, used + 1);
    while (*path) {
        while (*path == '/') {
            path++;
        }
        uint32_t n = 0;
        while (path[n] && path[n] != '/') {
            n++;
        }
        if (n == 2 && path[0] == '.' && path[1] == '.') {
            if (!used) {
                return 0;
            }
            while (used && out[--used] != '/') {
            }
        } else if (n && !(n == 1 && path[0] == '.')) {
            if (used + n + 2 > room) {
                return 0;
            }
            if (used) {
                out[used++] = '/';
            }
            memcpy(out + used, path, n);
            used += n;
        }
        out[used] = 0;
        path += n;
    }
    return used != 0;
}

static uint32_t place_of(const struct songs *s, const char *path)
{
    struct path_key k;
    path_key(path, &k);
    uint32_t slot = songs_find(s, k.whole);
    return slot == NONE        ? NONE
           : slot & TABLE_FILE ? found_at(s, slot & ~TABLE_FILE)->place
                               : known_at(s, slot)->place;
}

static int begins(const char *text, const char *with)
{
    while (*with && order_lower((unsigned char)*text) == (unsigned char)*with) {
        text++;
        with++;
    }
    return !*with;
}

static int hex(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
}

/* A path from a computer, an iPod or a URL. */
static uint32_t find_entry(const struct songs *s, const char *folder, char *line)
{
    char path[LINE];
    int absolute = 0;
    for (const char *p = line; *p; p++) {
        if (p[0] == ':' && p[1] == '/' && p[2] == '/' && p - line > 1) {
            if (!begins(line, "file://")) {
                return NONE;
            }
            line += 7;
            line += begins(line, "localhost/") ? 9 : 0;
            if (*line != '/') {
                return NONE;
            }
            char *to = line;
            for (const char *from = line; *from; from++) {
                int high = *from == '%' ? hex(from[1]) : -1, low = high < 0 ? -1 : hex(from[2]);
                if (low >= 0 && (high || low)) {
                    *to++ = (char)(high << 4 | low);
                    from += 2;
                } else {
                    *to++ = *from;
                }
            }
            *to = 0;
            break;
        }
    }
    for (char *p = line; *p; p++) {
        *p = *p == '\\' ? '/' : *p;
    }
    if (line[0] && line[1] == ':') {
        line += 2;
        absolute = 1;
    }
    absolute |= *line == '/';
    uint32_t place = NONE;
    if (!absolute) {
        if (normal(path, sizeof path, folder, line) && (place = place_of(s, path)) != NONE) {
            return place;
        }
        if (normal(path, sizeof path, "Music", line) && (place = place_of(s, path)) != NONE) {
            return place;
        }
    } else if (!normal(path, sizeof path, "", line)) {
        return NONE;
    }
    /* The volume can have any name on a computer. */
    for (const char *p = line; *p; p++) {
        if ((p == line || p[-1] == '/') && path_root(p) < 3 && normal(path, sizeof path, "", p) &&
            (place = place_of(s, path)) != NONE) {
            return place;
        }
    }
    return NONE;
}

/* ---- A file ---- */

/* One line as UTF-8. Old files have one byte for each character, and some
 * programs write each half of a surrogate pair alone. */
static void clean(char *out, const unsigned char *in, uint32_t bytes)
{
    int valid = 1;
    for (int again = 0; again < 2; again++) {
        uint32_t used = 0, high = 0;
        for (uint32_t i = 0; i < bytes && used < LINE - 8;) {
            uint32_t c = in[i++], more = !valid || c < 0x80 ? 0 : c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
            if (valid && c >= 0x80 && (c < 0xc2 || c > 0xf4)) {
                valid = 0;
                break;
            }
            c &= more ? 0x3f >> more : 0xff;
            for (; more && i < bytes && (in[i] & 0xc0) == 0x80; more--) {
                c = c << 6 | (in[i++] & 63);
            }
            if (more) {
                valid = 0;
                break;
            }
            if (c >= 0xd800 && c < 0xdc00) {
                high = c;
                continue;
            }
            if (c >= 0xdc00 && c < 0xe000) {
                c = high ? 0x10000 + ((high - 0xd800) << 10) + c - 0xdc00 : 0xfffd;
            }
            high = 0;
            used += utf8_put(out + used, c);
        }
        out[used] = 0;
        if (valid) {
            return;
        }
        if (again) {
            return;
        }
    }
}

static char *trimmed(char *line)
{
    while (*line == ' ' || *line == '\t') {
        line++;
    }
    uint32_t n = (uint32_t)strlen(line);
    while (n && (line[n - 1] == ' ' || line[n - 1] == '\t')) {
        line[--n] = 0;
    }
    if (n > 1 && line[0] == '"' && line[n - 1] == '"') {
        line[n - 1] = 0;
        line++;
    }
    return line;
}

struct reading {
    struct playlists *l;
    struct sync_list *list;
    char folder[NAME_MOST + 1];
    char title[256], line[LINE];
    unsigned char raw[LINE];
    unsigned char chunk[CHUNK];
    uint32_t used, unresolved;
    const char *why;
};

static void take_line(struct reading *r)
{
    struct songs *s = r->l->s;
    uint32_t used = r->used;
    r->used = 0;
    if (!used || (used == LINE && r->raw[0] == '#')) {
        return;
    }
    clean(r->line, r->raw, used == LINE ? LINE - 1 : used);
    char *line = trimmed(r->line);
    if (begins(line, "#playlist:")) {
        line = trimmed(line + 10);
        uint32_t n = (uint32_t)strlen(line);
        if (n && n < sizeof r->title) {
            memcpy(r->title, line, n + 1);
        }
        return;
    }
    if (*line == '#' || !*line) {
        return;
    }
    char entry[96];
    uint32_t n = (uint32_t)strlen(line);
    memcpy(entry, line, n < sizeof entry ? n + 1 : sizeof entry);
    entry[sizeof entry - 1] = 0;
    uint32_t place = used == LINE ? NONE : find_entry(s, r->folder, line);
    if (place == NONE) {
        if (!r->unresolved++) {
            s->host->note(s->host->handle, NOTE_ENTRY, text_at(s, r->list->path), entry);
        }
        return;
    }
    if (r->list->items == ENTRIES_MOST) {
        r->why = "more than 32768 entries";
        return;
    }
    uint32_t *item = vector_add(s, &r->l->items, 4, 1);
    if (item) {
        *item = place;
        r->list->items++;
    }
}

/* Nonzero with r->why when the file is no use. */
static int read_file(struct reading *r)
{
    struct songs *s = r->l->s;
    struct disk_file file;
    char path[NAME_MOST + 2] = "/";
    uint32_t n = (uint32_t)strlen(text_at(s, r->list->path));
    memcpy(path + 1, text_at(s, r->list->path), n + 1);
    memcpy(r->folder, path + 1, n + 1);
    while (n && r->folder[n - 1] != '/') {
        n--;
    }
    r->folder[n ? n - 1 : 0] = 0;
    r->title[0] = 0;
    r->why = NULL;
    r->used = r->unresolved = 0;
    r->list->first = r->l->items.count;
    r->list->items = 0;
    if (disk_open(&file, path) != OPENED) {
        s->counts->again = 1;
        r->why = "the playlist cannot be read";
        return 1;
    }
    struct source in = disk_source(&file);
    for (uint32_t at = 0; at < in.size && !r->why && !s->failed; at += n) {
        n = in.size - at < CHUNK ? in.size - at : CHUNK;
        if (in.read(in.handle, at, r->chunk, n)) {
            s->counts->again = 1;
            r->why = "the playlist cannot be read";
            break;
        }
        uint32_t i = !at && n > 2 && !memcmp(r->chunk, "\xef\xbb\xbf", 3) ? 3 : 0;
        for (; i < n && !r->why; i++) {
            unsigned char c = r->chunk[i];
            if (!c) {
                r->why = "the playlist contains NUL";
            } else if (c == '\n' || c == '\r') {
                take_line(r);
            } else if (r->used < LINE) {
                r->raw[r->used++] = c;
            }
        }
    }
    disk_close(&file);
    if (!r->why) {
        take_line(r);
    }
    if (!r->why && !r->list->items) {
        r->why = "no entry has a song";
    }
    return r->why != NULL;
}

/* ---- All of them ---- */

static struct sync_list *list_at(const struct playlists *l, uint32_t i)
{
    return (struct sync_list *)l->s->lists.items + i;
}

/* The name without its folder and, for a file, its ending. */
static uint32_t plain_name(struct songs *s, const struct sync_list *list)
{
    char name[NAME_MOST + 1];
    const char *path = text_at(s, list->path), *from = path;
    for (const char *p = path; *p; p++) {
        from = *p == '/' ? p + 1 : from;
    }
    memcpy(name, from, strlen(from) + 1);
    char *end = NULL;
    for (char *p = name; *p && list->file; p++) {
        end = *p == '.' && p > name ? p : end;
    }
    if (end) {
        *end = 0;
    }
    return text_add(s, name);
}

static void keep(struct sync_list *list, struct old_list *old)
{
    if (old) {
        old->claimed = 1;
        list->kind = LIST_KEEP;
        list->id = old->id;
        list->items = old->items;
        list->resolved = old->items != 0;
    } else {
        list->kind = LIST_DROP;
    }
}

static void resolve_file(struct playlists *l, struct sync_list *list, struct reading *r)
{
    struct songs *s = l->s;
    const struct sync_counts *n = s->counts;
    struct old_list *old = find_old(l, list->id);
    if (old && old->stamp >> 1 == list->stamp >> 1 && !n->moved && !n->removed &&
        !(old->stamp & 1 && n->added)) {
        keep(list, old);
        return;
    }
    r->list = list;
    if (read_file(r)) {
        l->items.count = list->first;
        old = old ? old : find_name(l, name_hash(text_at(s, list->name)));
        s->host->note(s->host->handle, NOTE_LIST, text_at(s, list->path), r->why);
        keep(list, old);
        return;
    }
    if (*r->title) {
        list->name = text_add(s, r->title);
    }
    list->stamp |= r->unresolved != 0;
    list->resolved = 1;
    if (old) {
        old->claimed = 1;
    }
    list->fresh = 1;
}

static int by_name(const struct songs *s, const struct member *a, const struct member *b)
{
    return strcmp(text_at(s, a->name), text_at(s, b->name));
}

static void resolve_folder(struct playlists *l, struct sync_list *list)
{
    struct songs *s = l->s;
    struct old_list *old = find_old(l, list->id);
    for (uint32_t i = 0; i < s->lists.count; i++) {
        const struct sync_list *other = list_at(l, i);
        if (other->file && other->folder == list->folder && other->resolved) {
            list->kind = LIST_DROP;
            return;
        }
    }
    if (old && !list->changed) {
        keep(list, old);
        return;
    }
    if (!list->items) {
        list->kind = LIST_DROP;
        return;
    }
    struct member *m = (struct member *)s->members.items + list->first;
    for (uint32_t gap = list->items / 2; gap; gap /= 2) {
        for (uint32_t i = gap; i < list->items; i++) {
            struct member one = m[i];
            uint32_t j = i;
            for (; j >= gap && by_name(s, &one, &m[j - gap]) < 0; j -= gap) {
                m[j] = m[j - gap];
            }
            m[j] = one;
        }
    }
    uint32_t first = l->items.count, items = 0, stamp = 0x811c9dc5;
    for (uint32_t i = 0; i < list->items; i++) {
        uint32_t slot = songs_find(s, m[i].key);
        uint32_t place = slot == NONE        ? NONE
                         : slot & TABLE_FILE ? found_at(s, slot & ~TABLE_FILE)->place
                                             : known_at(s, slot)->place;
        uint32_t *item = place == NONE ? NULL : vector_add(s, &l->items, 4, 1);
        if (item) {
            *item = place;
            items++;
            stamp = (stamp ^ (uint32_t)m[i].key ^ (uint32_t)(m[i].key >> 32)) * 16777619;
        }
    }
    /* The songs in it, so that the same ones give the same playlist. */
    list->stamp = stamp | 1;
    list->first = first;
    list->items = items;
    if (!items || (old && old->stamp == list->stamp)) {
        l->items.count = first;
        keep(list, old);
        return;
    }
    if (old) {
        old->claimed = 1;
    }
    list->fresh = 1;
}

static void sift(struct playlists *l, uint32_t root, uint32_t count)
{
    struct sync_list top = *list_at(l, root);
    const char *name = text_at(l->s, top.path);
    for (uint32_t child; (child = 2 * root + 1) < count; root = child) {
        child += child + 1 < count && strcmp(text_at(l->s, list_at(l, child)->path),
                                             text_at(l->s, list_at(l, child + 1)->path)) < 0;
        if (strcmp(text_at(l->s, list_at(l, child)->path), name) <= 0) {
            break;
        }
        *list_at(l, root) = *list_at(l, child);
    }
    *list_at(l, root) = top;
}

static void sort(struct playlists *l)
{
    uint32_t count = l->s->lists.count;
    for (uint32_t i = count / 2; i--;) {
        sift(l, i, count);
    }
    for (uint32_t n = count; n > 1; n--) {
        struct sync_list last = *list_at(l, n - 1);
        *list_at(l, n - 1) = *list_at(l, 0);
        *list_at(l, 0) = last;
        sift(l, 0, n - 1);
    }
}

int playlists_resolve(struct playlists *l)
{
    struct songs *s = l->s;
    struct reading *r = s->host->alloc(s->host->handle, sizeof *r);
    if (!r) {
        return 1;
    }
    r->l = l;
    sort(l);
    for (uint32_t i = 0; i < s->lists.count && !s->failed; i++) {
        uint32_t name = plain_name(s, list_at(l, i));
        list_at(l, i)->name = name;
        if (list_at(l, i)->file) {
            resolve_file(l, list_at(l, i), r);
        }
    }
    uint32_t shown = 0;
    for (uint32_t i = 0; i < s->lists.count && !s->failed; i++) {
        struct sync_list *list = list_at(l, i);
        if (!list->file) {
            resolve_folder(l, list);
        }
        if (list->kind != LIST_DROP && ++shown > LISTS_MOST) {
            s->host->note(s->host->handle, NOTE_LIST, text_at(s, list->path), "more than 4096 playlists");
            list->kind = LIST_DROP;
            shown--;
            const struct old_list *old = find_old(l, list->id);
            l->changed |= old && old->claimed;
        }
        l->changed |= list->fresh && list->kind != LIST_DROP;
    }
    s->host->release(s->host->handle, r);
    s->counts->lists = shown;
    /* What no file or folder stands for: gone, or in a folder that nobody
     * could list. One of Folder Sync 0.1 with a new version of it is gone. */
    for (uint32_t i = 0; i < l->old.count; i++) {
        struct old_list *old = old_at(l, i);
        int away = old->stamp ? s->missing >> (old->id & 3) & 1 : s->missing & 5;
        for (uint32_t j = 0; j < s->lists.count && !old->claimed && !old->stamp && away; j++) {
            const struct sync_list *list = list_at(l, j);
            away = list->kind == LIST_DROP || name_hash(text_at(s, list->name)) != old->name;
        }
        if (!old->claimed && (s->unread || away)) {
            old->keep = 1;
            s->counts->lists++;
        } else if (!old->claimed) {
            l->changed = 1;
        }
    }
    return s->failed;
}

/* ---- For the writer ---- */

static void restart(void *ctx)
{
    ((struct playlists *)ctx)->at = 0;
}

static int next(void *ctx, struct list *out)
{
    struct playlists *l = ctx;
    for (;; l->at++) {
        if (l->at < l->old.count) {
            const struct old_list *old = old_at(l, l->at);
            if (old->keep) {
                *out = (struct list){.id = old->id};
                break;
            }
            continue;
        }
        if (l->at - l->old.count >= l->s->lists.count) {
            return 0;
        }
        const struct sync_list *list = list_at(l, l->at - l->old.count);
        if (list->kind == LIST_KEEP) {
            *out = (struct list){.id = list->id};
            break;
        }
        if (list->kind != LIST_DROP) {
            *out = (struct list){list->id, list->stamp, list->items, text_at(l->s, list->name)};
            l->item = list->first;
            break;
        }
    }
    l->at++;
    return 1;
}

static int item(void *ctx, uint32_t *song)
{
    struct playlists *l = ctx;
    *song = ((const uint32_t *)l->items.items)[l->item++];
    return 0;
}

struct lists playlists_out(struct playlists *l)
{
    return (struct lists){l, restart, next, item};
}

void playlists_free(struct playlists *l)
{
    const struct sync_host *h = l->s->host;
    void *used[] = {l->old.items, l->items.items};
    for (int i = 0; i < 2; i++) {
        if (used[i]) {
            h->release(h->handle, used[i]);
        }
    }
}
