// SPDX-License-Identifier: GPL-3.0-only
/* test_tags FORMAT FILE...: one line of fields for each file. */
#include "tags.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t reads, bytes, fail;

static int read_file(void *f, uint32_t at, void *out, uint32_t n)
{
    bytes += n;
    return ++reads == fail || fseek(f, at, SEEK_SET) || fread(out, 1, n, f) != n;
}

int main(int argc, char **argv)
{
    static struct tags_work work;
    static struct tags t, again;
    enum tag_format format = (enum tag_format)atoi(argv[1]);
    for (int i = 2; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        assert(f && !fseek(f, 0, SEEK_END));
        struct source in = {f, (uint32_t)ftell(f), read_file};
        reads = bytes = fail = 0;
        enum tags_result result = tags_read(in, format, NULL, &work, &t);
        uint32_t count = reads;
        printf("%d\t%u\t%u\t", result, reads, bytes);
        for (int k = 0; k < TAG_TEXTS; k++) {
            printf("%s\t", t.text[k]);
        }
        printf("%u/%u\t%u/%u\t%u\t%u\t%u\t%u\t%u\t%llu\t%u\t%u\t%u\t%u\t%u\t%u:%u:%u:%u\t%u/%u/%u/%u\t%s\n",
               t.track, t.tracks, t.disc, t.discs, t.year, t.rate, t.channels, t.bitrate, t.duration,
               (unsigned long long)t.samples, t.start_padding, t.end_padding, t.gapless_bytes, t.sound_check,
               t.compilation, t.cover, t.cover_at, t.cover_size, t.cover_skip, t.video, t.kind, t.season,
               t.episode, t.why ? t.why : "");
        /* A failed read is never a result. */
        for (fail = 1; fail <= count; fail++) {
            reads = 0;
            assert(tags_read(in, format, NULL, &work, &again) == TAGS_IO);
        }
        fclose(f);
    }
}
