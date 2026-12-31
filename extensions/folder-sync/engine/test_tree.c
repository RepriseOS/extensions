// SPDX-License-Identifier: GPL-3.0-only
/* test_tree OLD NEW: update the tree of one volume to the next from the
 * sectors that differ, and compare it with a new one. */
#include "tree.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WORDS = 1 << 18 };

static unsigned char *image, *images[2];
static uint32_t sectors, reads, fail_at;
static struct fat_volume volume;

static int read_image(void *handle, uint32_t sector, void *out, uint32_t count)
{
    (void)handle;
    reads++;
    if (sector > sectors || count > sectors - sector || (fail_at && sector == fail_at)) {
        return 1;
    }
    memcpy(out, image + (size_t)sector * FAT_SECTOR, (size_t)count * FAT_SECTOR);
    return 0;
}

static int valid(const struct tree *t)
{
    struct tree copy = *t;
    return tree_valid(&copy) && copy.folders == t->folders && copy.unread == t->unread;
}

static struct tree make(uint32_t capacity)
{
    /* Exactly the capacity, for AddressSanitizer. */
    return (struct tree){.words = malloc(capacity * 4u), .capacity = capacity};
}

static enum tree_result build(struct tree *t, const struct tree *old, const struct writes *w)
{
    reads = 0;
    assert(fat_open(&volume, (struct fat_disk){NULL, read_image}) == FAT_OK);
    struct tree_reader reader = tree_volume(&volume);
    return tree_build(t, &reader, old, w);
}

static uint32_t find(const struct tree *t, uint64_t path, struct tree_folder *f)
{
    for (uint32_t at = 0; tree_folder(t, at, f); at = tree_next(t, f->at)) {
        if (f->path == path) {
            return f->at;
        }
    }
    return 0;
}

static void check_paths(const struct tree *t)
{
    struct tree_folder f, parent;
    char path[4096], above[4096];
    for (uint32_t at = 0; tree_folder(t, at, &f); at = tree_next(t, f.at)) {
        assert(tree_path(t, f.at, path, sizeof path) && tree_hash(path) == f.path);
        assert(!path[0] || !tree_path(t, f.at, path, (uint32_t)strlen(path)));
        if (f.parent) {
            assert(tree_folder(t, f.parent, &parent) && tree_path(t, f.parent, above, sizeof above));
            assert(!strncmp(path, above, strlen(above)));
        }
    }
}

/* The same folders with the same contents, in any order. */
static void same(const struct tree *a, const struct tree *b)
{
    struct tree_folder x, y;
    assert(a->folders == b->folders && a->used == b->used);
    for (uint32_t at = 0; tree_folder(a, at, &x); at = tree_next(a, x.at)) {
        uint32_t other = find(b, x.path, &y);
        assert(other && x.cluster == y.cluster && x.kind == y.kind);
        assert(a->words[x.at] == b->words[other]);
        assert(!memcmp(a->words + x.at + 4, b->words + other + 4, 8));
    }
}

int main(int argc, char **argv)
{
    long bytes = 0;
    assert(argc == 3);
    for (int i = 0; i < 2; i++) {
        FILE *f = fopen(argv[1 + i], "rb");
        assert(f && !fseek(f, 0, SEEK_END));
        bytes = ftell(f);
        rewind(f);
        images[i] = malloc((size_t)bytes);
        assert(images[i] && fread(images[i], 1, (size_t)bytes, f) == (size_t)bytes);
        fclose(f);
    }
    sectors = (uint32_t)(bytes / FAT_SECTOR);
    struct writes w = {0}, none = {0};
    for (uint32_t i = 0; i < sectors; i++) {
        if (memcmp(images[0] + (size_t)i * FAT_SECTOR, images[1] + (size_t)i * FAT_SECTOR, FAT_SECTOR)) {
            writes_add(&w, i, 1);
        }
    }

    struct tree old = make(WORDS), updated = make(WORDS), fresh = make(WORDS);
    image = images[0];
    assert(build(&old, NULL, NULL) == TREE_OK && old.changed == old.folders && !old.unread);
    check_paths(&old);
    assert(valid(&old) && tree_untouched(&old, &none) && !tree_untouched(&old, NULL));
    assert(build(&updated, &old, &none) == TREE_OK && !updated.changed && !updated.listed);
    same(&old, &updated);
    assert(build(&updated, &old, NULL) == TREE_OK && !updated.changed && updated.listed == old.folders);
    same(&old, &updated);

    image = images[1];
    assert(build(&fresh, NULL, NULL) == TREE_OK);
    uint32_t all = reads;
    assert(build(&updated, &old, &w) == TREE_OK && valid(&updated));
    uint32_t few = reads, listed = updated.listed, changed = 0;
    same(&updated, &fresh);
    check_paths(&updated);
    struct tree_folder f, before;
    for (uint32_t at = 0; tree_folder(&updated, at, &f); at = tree_next(&updated, f.at)) {
        uint32_t was = find(&old, f.path, &before);
        int differs = !was || memcmp(old.words + was + 4, updated.words + f.at + 4, 8);
        assert(differs == (f.flags & TREE_CHANGED));
        changed += (uint32_t)differs;
    }
    assert(changed == updated.changed);
    assert(!tree_untouched(&old, &w) || !changed);
    printf("folders=%u listed=%u changed=%u reads=%u/%u words=%u\n", updated.folders, listed, changed, few,
           all, updated.used);

    /* Every capacity either holds the tree or says so. */
    for (uint32_t capacity = 0; capacity < fresh.used + 64; capacity += 1 + capacity / 16) {
        struct tree small = make(capacity);
        enum tree_result result = build(&small, NULL, NULL);
        assert(result == TREE_FULL || result == TREE_OK);
        assert(result != TREE_OK || small.used == fresh.used);
        free(small.words);
    }

    /* A folder that cannot be read is reported and listed again. */
    for (uint32_t at = 0; tree_folder(&fresh, at, &f); at = tree_next(&fresh, f.at)) {
        if (!f.parent) {
            continue;
        }
        fail_at = volume.data + (f.cluster - 2) * volume.sectors_per_cluster;
        assert(build(&updated, &fresh, NULL) == TREE_OK && updated.unread == 1 && valid(&updated));
        assert(find(&updated, f.path, &before) && before.flags == (TREE_CHANGED | TREE_UNREAD));
        assert(!tree_untouched(&updated, &none));
        fail_at = 0;
        assert(build(&old, &updated, &none) == TREE_OK && !old.unread);
        same(&old, &fresh);
    }

    /* A damaged file is refused, or can at least be used. */
    srand(7);
    unsigned refused = 0;
    for (unsigned round = 0; round < 400; round++) {
        struct tree damaged = make(fresh.used);
        memcpy(damaged.words, fresh.words, fresh.used * 4u);
        damaged.used = round % 3 ? fresh.used : 1 + (uint32_t)rand() % fresh.used;
        damaged.words[(uint32_t)rand() % fresh.used] =
            round % 2 ? (uint32_t)rand() : (uint32_t)rand() % fresh.used;
        if (!tree_valid(&damaged)) {
            refused++;
        } else {
            char path[4096];
            for (uint32_t at = 0; tree_folder(&damaged, at, &f); at = tree_next(&damaged, f.at)) {
                tree_path(&damaged, f.at, path, sizeof path);
            }
            assert(build(&updated, &damaged, &none) == TREE_OK);
        }
        free(damaged.words);
    }
    assert(refused > 100);

    /* A damaged volume ends in a result. */
    uint32_t fat = volume.fat, data = volume.data;
    unsigned char *whole = images[0];
    memcpy(whole, image, (size_t)bytes);
    for (unsigned round = 0; round < 60; round++) {
        size_t base = (round % 2 ? fat : data) * (size_t)FAT_SECTOR, span = round % 2 ? 8192 : 262144;
        for (unsigned i = 0; i <= round % 40; i++) {
            image[base + (size_t)rand() % span] = (unsigned char)rand();
        }
        build(&updated, &fresh, round % 3 ? NULL : &w);
        memcpy(image, whole, (size_t)bytes);
    }
    free(old.words);
    free(updated.words);
    free(fresh.words);
    free(images[0]);
    free(images[1]);
}
