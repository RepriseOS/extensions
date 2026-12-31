// SPDX-License-Identifier: GPL-3.0-only
/* test_writer ROOT OLD NEW SCRIPT: writes a library. A line of SCRIPT, with tabs:
 *   keep OFFSET ART PLAYS PATH      PLAYS: six numbers with commas, or -
 *   add PATH FORMAT TYPE MODIFIED ADDED EXTENSION OLD-OFFSET
 *   list ID STAMP NAME SONGS        SONGS: places with commas, or -
 *   same ID
 * FAIL=n fails the n-th read or write. */
#include "row.h"
#include "writer.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t calls, fail;

static int read_file(void *f, uint32_t at, void *out, uint32_t n)
{
    return ++calls == fail || fseek(f, at, SEEK_SET) || fread(out, 1, n, f) != n;
}

static int write_file(void *f, uint32_t at, const void *data, uint32_t n)
{
    return ++calls == fail || fseek(f, at, SEEK_SET) || fwrite(data, 1, n, f) != n;
}

static struct source open_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return (struct source){NULL, 0, read_file};
    }
    fseek(f, 0, SEEK_END);
    return (struct source){f, (uint32_t)ftell(f), read_file};
}

static char *lines[70000][9];
static uint32_t count;

struct playlists {
    uint32_t at;
    char *songs;
};

static void restart(void *context)
{
    ((struct playlists *)context)->at = 0;
}

static int next_list(void *context, struct list *out)
{
    struct playlists *p = context;
    for (; p->at < count; p->at++) {
        char **f = lines[p->at];
        if (strcmp(f[0], "list") && strcmp(f[0], "same")) {
            continue;
        }
        p->at++;
        memset(out, 0, sizeof *out);
        out->id = (uint32_t)strtoul(f[1], NULL, 0);
        if (f[0][0] == 'l') {
            out->stamp = (uint32_t)strtoul(f[2], NULL, 0);
            out->name = f[3];
            p->songs = f[4];
            for (char *c = f[4]; *f[4] != '-' && *c; c++) {
                out->items += *c == ',';
            }
            out->items += *f[4] != '-';
        }
        return 1;
    }
    return 0;
}

static int next_song(void *context, uint32_t *song)
{
    struct playlists *p = context;
    *song = (uint32_t)strtoul(p->songs, &p->songs, 10);
    p->songs += *p->songs == ',';
    return 0;
}

int main(int argc, char **argv)
{
    static struct library library;
    static struct writer writer;
    static struct order order;
    static struct tags_work work;
    static struct tags tags;
    static unsigned char buffer[20000], block[BLOCK_BYTES], row[ROW_BYTES], line[1 << 20];
    assert(argc == 5);
    FILE *script = fopen(argv[4], "r");
    uint32_t added = 0, next_id = 1;
    while (script && fgets((char *)line, sizeof line, script)) {
        char *at = strdup((char *)line);
        at[strcspn(at, "\n")] = 0;
        for (int i = 0; i < 9; i++) {
            lines[count][i] = strsep(&at, "\t");
        }
        added += lines[count++][0][0] == 'a';
    }
    fail = getenv("FAIL") ? (uint32_t)atoi(getenv("FAIL")) : 0;
    struct cursor old = {.file = open_file(argv[2]), .block = block, .room = sizeof block};
    enum result opened = library_open(&old, &library);
    if (opened != COMPLETE) {
        printf("open %d\n", opened);
        return 2;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (!strcmp(lines[i][0], "keep")) {
            const unsigned char *p = record_view(&old, (uint32_t)atoi(lines[i][1]), 20, old.file.size);
            if (!p) {
                return 1;
            }
            next_id = word(p + 16) >= next_id ? word(p + 16) + 1 : next_id;
        }
    }
    FILE *out = fopen(argv[3], "wb+"), *spill = tmpfile();
    uint32_t albums = getenv("ALBUMS") ? (uint32_t)atoi(getenv("ALBUMS")) : added + 8;
    uint32_t bytes = writer_bytes(&library, added, albums);
    void *memory = malloc(bytes);
    struct writer_setup setup = {.old = &old,
                                 .library = &library,
                                 .out = {out, write_file},
                                 .spill_out = {spill, write_file},
                                 .spill_in = {spill, 0, read_file},
                                 .order = &order,
                                 .memory = memory,
                                 .bytes = bytes,
                                 .buffer = buffer,
                                 .buffer_bytes = sizeof buffer,
                                 .added = added,
                                 .new_albums = albums,
                                 .next_song = next_id,
                                 .now =
                                     getenv("NOW") ? (uint32_t)strtoul(getenv("NOW"), NULL, 0) : 3786000000u,
                                 .seed = 77};
    writer_begin(&writer, &setup);
    for (uint32_t i = 0; i < count; i++) {
        char **f = lines[i];
        if (!strcmp(f[0], "keep")) {
            struct plays plays;
            struct edit edit = {.path = *f[4] ? f[4] : NULL};
            if (*f[2] != '-') {
                edit.set_art = 1;
                edit.art = (uint32_t)atoi(f[2]);
                edit.art_bytes = edit.art ? 1234 : 0;
            }
            if (*f[3] != '-') {
                assert(sscanf(f[3], "%u,%u,%u,%u,%u,%u", &plays.count, &plays.last, &plays.bookmark,
                              &plays.rating, &plays.skips, &plays.last_skip) == 6);
                edit.plays = &plays;
            }
            if (writer_keep(&writer, (uint32_t)atoi(f[1]), &edit)) {
                return writer.full ? 3 : 1;
            }
        } else if (!strcmp(f[0], "add")) {
            char path[4096];
            unsigned char head[ROW_HEAD];
            snprintf(path, sizeof path, "%s/%s", argv[1], f[1]);
            struct source song = open_file(path);
            enum tags_result result = tags_read(song, (enum tag_format)atoi(f[2]), NULL, &work, &tags);
            if (song.handle) {
                fclose(song.handle);
            }
            if (result != TAGS_OK) {
                fprintf(stderr, "%s: %d %s\n", f[1], result, tags.why ? tags.why : "");
                return 1;
            }
            struct row_file file = {.path = f[1],
                                    .type = __builtin_bswap32(word((unsigned char *)f[3])),
                                    .modified = (uint32_t)strtoul(f[4], NULL, 10),
                                    .added = (uint32_t)strtoul(f[5], NULL, 10),
                                    .size = song.size,
                                    .extension = f[6][0] == '1'};
            uint32_t id = 0;
            if (*f[7] != '-') {
                const unsigned char *p = record_view(&old, (uint32_t)atoi(f[7]), ROW_HEAD, old.file.size);
                if (!p) {
                    return 1;
                }
                memcpy(head, p, ROW_HEAD);
                file.old = head;
                file.old_bytes = word(head + 4) < ROW_HEAD ? word(head + 4) : ROW_HEAD;
                id = word(head + 16);
            }
            if (tags.video) {
                row_episode(f[1], &tags);
            }
            uint32_t n = row_build(row, &file, &tags);
            assert(n && n <= ROW_BYTES);
            if (writer_add(&writer, row, n, id)) {
                return 1;
            }
        }
    }
    struct playlists playlists = {0};
    struct lists lists = {&playlists, restart, next_list, next_song};
    if (writer_finish(&writer, &lists)) {
        return 1;
    }
    /* The sum has to be the one of the file. */
    uint32_t sum = 1, n;
    fail = 0;
    fflush(out);
    rewind(out);
    while ((n = (uint32_t)fread(line, 1, sizeof line, out))) {
        sum = record_sum(sum, line, n);
    }
    assert(sum == writer_sum(&writer) && (uint32_t)ftell(out) == writer.written);
    printf("%u calls, %u bytes of memory, %u bytes\n", calls, bytes, writer.written);
    fclose(out);
    free(memory);
}
