/* SPDX-License-Identifier: GPL-3.0-only */

/* Host test of zip.c:
 *   cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(SDK)
 *      zip_test.c zip.c -o test && ./test [package.eapp ...]
 * Builds ZIP files of its own, good ones and ones the reader refuses. With
 * files, prints what the reader finds in them. In each it then tries every
 * flipped bit and every cut in the last 20,000 bytes, where the list of files
 * is. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zip.h"

static uint8_t *data;
static uint32_t size;

static int read_data(void *ctx, uint32_t at, void *out, uint32_t bytes)
{
    (void)ctx;
    if (at > size || bytes > size - at)
        return 0;
    memcpy(out, data + at, bytes);
    return 1;
}

static const char *look(int print)
{
    struct zip_file file = {read_data, NULL, size};
    struct zip_directory directory;
    struct zip_index index;
    if (!zip_find_directory(&file, &directory))
        return "no list";
    void *space = malloc(directory.bytes);
    const char *problem = zip_read_index(&file, &directory, space, &index);
    const struct zip_entry *entry = index.first;
    for (uint32_t i = 0; !problem && i < index.count; i++, entry = zip_next(entry)) {
        uint32_t at = zip_data(&file, &index, entry);
        assert(!at || at + entry->bytes <= size);
        assert(zip_find(&index, entry->name) == entry);
        if (print && i < 6)
            printf("  %-24s %8u at %u%s\n", entry->name, entry->bytes, at,
                   at % 4096 ? "  UNALIGNED" : "");
    }
    if (print && !problem)
        printf("  %u files, list %u bytes\n", index.count, directory.bytes);
    free(space);
    return problem;
}

static void damage(void)
{
    const uint32_t whole = size, from = whole > 20000 ? whole - 20000 : 0;
    for (uint32_t at = from; at < whole; at++)
        for (int bit = 0; bit < 8; bit++) {
            data[at] ^= 1 << bit;
            look(0);
            data[at] ^= 1 << bit;
        }
    for (size = from; size < whole; size++)
        look(0);
    size = whole;
}

/* A file of a ZIP made here. `pad` bytes go in its own header only, as
 * eapp-pack writes them. */
struct part {
    const char *name, *text;
    uint32_t pad, method, flags;
};

static void put(uint32_t value, int bytes)
{
    while (bytes--) {
        data[size++] = value;
        value >>= 8;
    }
}

static void put_text(const char *text)
{
    memcpy(data + size, text, strlen(text));
    size += strlen(text);
}

/* The fields both headers share, from the flags to the length of the name. */
static void put_fields(const struct part *part)
{
    put(part->flags, 2);
    put(part->method, 2);
    put(0, 4); /* time and date */
    put(0, 4); /* checksum, which the reader leaves alone */
    put(strlen(part->text), 4);
    put(strlen(part->text), 4);
    put(strlen(part->name), 2);
}

static void build(const struct part *parts, uint32_t count, const char *comment)
{
    uint32_t at[8];
    assert(count <= 8);
    size = 0;
    for (uint32_t i = 0; i < count; i++) {
        at[i] = size;
        put(0x04034b50, 4);
        put(20, 2);
        put_fields(&parts[i]);
        put(parts[i].pad, 2);
        put_text(parts[i].name);
        memset(data + size, 0, parts[i].pad);
        size += parts[i].pad;
        put_text(parts[i].text);
    }
    const uint32_t list = size;
    for (uint32_t i = 0; i < count; i++) {
        put(0x02014b50, 4);
        put(20, 2);
        put(20, 2);
        put_fields(&parts[i]);
        put(0, 2 + 2 + 2 + 2 + 4); /* extra, comment, disk, attributes */
        put(at[i], 4);
        put_text(parts[i].name);
    }
    const uint32_t list_bytes = size - list;
    put(0x06054b50, 4);
    put(0, 4);
    put(count, 2);
    put(count, 2);
    put(list_bytes, 4);
    put(list, 4);
    put(strlen(comment), 2);
    put_text(comment);
}

static void refused(const char *reason, struct part second)
{
    const struct part parts[] = {{.name = "Manifest.plist", .text = "plist"}, second};
    build(parts, 2, "");
    const char *problem = look(0);
    assert(problem && strstr(problem, reason));
}

static void own_files(void)
{
    data = malloc(65536);
    const struct part good[] = {
        {.name = "Manifest.plist", .text = "plist", .pad = 100},
        {.name = "music/", .text = ""},
        {.name = "music/One.mp3", .text = "sound", .pad = 7},
        {.name = "__MACOSX/music/._One.mp3", .text = "mac"},
        {.name = "empty.dat", .text = ""},
        {.name = "._empty.dat", .text = "mac"},
    };
    build(good, 6, "");
    struct zip_file file = {read_data, NULL, size};
    struct zip_directory directory;
    struct zip_index index;
    assert(zip_find_directory(&file, &directory) && directory.count == 6);
    void *space = malloc(directory.bytes);
    assert(!zip_read_index(&file, &directory, space, &index) && index.count == 3);
    const struct zip_entry *song = zip_find(&index, "MUSIC/one.mp3");
    assert(song && song->bytes == 5);
    assert(memcmp(data + zip_data(&file, &index, song), "sound", 5) == 0);
    const struct zip_entry *empty = zip_find(&index, "empty.dat");
    assert(empty && empty->bytes == 0 && zip_data(&file, &index, empty));
    assert(!zip_find(&index, "music/") && !zip_find(&index, "._empty.dat"));
    /* The song's own header says that it is compressed. */
    data[song->at + 8] = 8;
    assert(!zip_data(&file, &index, song));
    data[song->at + 8] = 0;
    free(space);
    damage();

    build(good, 6, "a comment");
    assert(look(0));
    refused("compressed", (struct part){.name = "a", .text = "a", .method = 8});
    refused("encrypted", (struct part){.name = "a", .text = "a", .flags = 1});
    refused("same name", (struct part){.name = "MANIFEST.PLIST", .text = "a"});
    refused("bad name", (struct part){.name = "../a", .text = "a"});
    refused("bad name", (struct part){.name = "/a", .text = "a"});
    refused("bad name", (struct part){.name = "a\\b", .text = "a"});
    free(data);
}

int main(int argc, char **argv)
{
    own_files();
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        assert(f);
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        rewind(f);
        data = malloc(size);
        assert(fread(data, 1, size, f) == size);
        fclose(f);
        const char *problem = look(1);
        printf("%s: %s\n", argv[i], problem ? problem : "good");
        damage();
        free(data);
    }
    puts("ok");
}
