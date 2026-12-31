// SPDX-License-Identifier: GPL-3.0-only
/* test_order: songs on standard input as binary records, lists on standard
 * output. */
#include "order.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint32_t number(void)
{
    uint32_t v = 0;
    return fread(&v, 4, 1, stdin) == 1 ? v : 0;
}

int main(int argc, char **argv)
{
    static const uint32_t kinds[] = {3, 5, 4, 7, 18, 35, 36, 29, 30, 31};
    static struct order o;
    static unsigned char text[65536];
    uint32_t songs = number(), bytes = order_bytes(songs) - (argc > 1 ? 65536 - (uint32_t)atoi(argv[1]) : 0);
    void *memory = malloc(bytes);
    clock_t start = clock();
    order_begin(&o, memory, bytes, songs);
    for (uint32_t i = 0; i < songs; i++) {
        struct order_song *s = order_add(&o);
        s->disc = (uint16_t)number();
        s->track = (uint16_t)number();
        s->season = (uint16_t)number();
        s->episode = (uint16_t)number();
        for (int k = 0; k < ORDER_TEXTS; k++) {
            uint32_t n = number();
            assert(n <= sizeof text && fread(text, 1, n, stdin) == n);
            order_text(&o, s, (enum order_text)k, text, n);
        }
    }
    assert(!order_add(&o));
    order_sort(&o);
    for (unsigned k = 0; k < sizeof kinds / sizeof *kinds; k++) {
        const uint32_t *list = order_list(&o, kinds[k]);
        fwrite(list, 4, songs, stdout);
        for (uint32_t i = 0; i < songs; i++) {
            int32_t letter = order_letter(&o, kinds[k], list[i]);
            fwrite(&letter, 4, 1, stdout);
        }
    }
    fprintf(stderr, "%u songs, %u keys, %u of %u bytes, %ld us\n", songs, o.texts, o.used + o.texts * 8,
            bytes, (long)((clock() - start) * 1000000 / CLOCKS_PER_SEC));
    free(memory);
}
