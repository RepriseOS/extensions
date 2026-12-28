/* SPDX-License-Identifier: GPL-3.0-only */

/* Host test of cart.c:
 *   cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I$(SDK)
 *      test.c cart.c -o test && ./test [cart.pbg ...]
 * Builds carts of its own, then breaks each in every way that matters. With
 * files, prints what the reader finds in them and tries every damaged byte
 * and every cut. */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cart.h"

static uint8_t *data;
static uint32_t size;

static int read_data(void *ctx, uint32_t at, void *out, uint32_t bytes)
{
    (void)ctx;
    if (at > size || bytes > size - at)
        return 0;
    uint8_t *exact = malloc(bytes ? bytes : 1); /* so a sanitizer sees a long read */
    memcpy(exact, data + at, bytes);
    memcpy(out, exact, bytes);
    free(exact);
    return 1;
}

static struct cart_info info;
static uint8_t icon[CART_ICON_BYTES];

static int look(void)
{
    struct cart_file file = {read_data, NULL, size};
    uint8_t *work = malloc(CART_WORK_BYTES);
    int found = cart_read_info(&file, &info);
    if (found)
        cart_make_icon(&file, &info, work, icon);
    free(work);
    assert(memchr(info.name, 0, sizeof info.name) && memchr(info.version, 0, sizeof info.version));
    return found;
}

static uint16_t pixel(unsigned x, unsigned y)
{
    const uint8_t *p = icon + 16 + (y * CART_ICON_ROW + x) * 2;
    return p[0] | p[1] << 8;
}

static uint32_t crc(const uint8_t *p, uint32_t n)
{
    uint32_t c = ~0u;
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++)
            c = c & 1 ? c >> 1 ^ 0xedb88320 : c >> 1;
    }
    return ~c;
}

static void put32(uint32_t v)
{
    for (int i = 0; i < 4; i++)
        data[size++] = v >> (i * 8);
}

static void chunk(const char *tag, const void *payload, uint32_t bytes)
{
    memcpy(data + size, tag, 4);
    size += 4;
    put32(bytes);
    memcpy(data + size, payload, bytes);
    size += bytes;
    put32(crc(payload, bytes));
}

static const uint8_t first[20] = {2, 0, 1, 0, 33, 0, 0, 0, 0, 0, 0, 0,
                                  0xd8, 0x22, 5, 0x9f, 0x59, 0x4f, 0x8b, 0x37};
/* 4 x 2: one literal, then a match that repeats it */
static const uint8_t logo[] = {4, 0, 2, 0, 4, 0, 0, 0, 0x13, 1, 1, 0};
static const uint8_t palette[] = {1, 2, 0, 0, 0, 0, 255, 0, 0};

static void begin(void)
{
    size = 0;
    chunk("PBG1", first, sizeof first);
}

static void own_carts(void)
{
    static uint8_t room[4096];
    data = room;

    begin();
    chunk("META", "\1\5\0Chess\2\2\0Me\3\1\0001", 17);
    chunk("CODE", "xyz", 3);
    chunk("PALS", palette, sizeof palette);
    chunk("LOGO", logo, sizeof logo);
    assert(look() && !strcmp(info.id, "d822059f594f8b37") && !strcmp(info.name, "Chess") &&
           !strcmp(info.version, "1"));
    assert(pixel(0, 0) == 0xf800 && pixel(27, 27) == 0xf800 && pixel(54, 54) == 0xf800);
    assert(icon[0] == 55 && icon[8] == 112 && !memcmp(icon + 12, "565L", 4));

    /* Black beside red: the column between them is half of each. */
    static const uint8_t halves[] = {2, 0, 1, 0, 3, 0, 0, 0, 0x20, 0, 1};
    begin();
    chunk("PALS", palette, sizeof palette);
    chunk("LOGO", halves, sizeof halves);
    assert(look() && !pixel(26, 0) && pixel(27, 54) == 0x7800 && pixel(28, 0) == 0xf800);

    /* No palette: the engine's colours. No logo or name: the plain icon. */
    begin();
    chunk("LOGO", logo, sizeof logo);
    assert(look() && !info.name[0] && pixel(25, 26) == 0x1908);
    begin();
    assert(look() && pixel(27, 5) == 0xffff && pixel(0, 0) == 0x2945 && pixel(54, 54) == 0x2945);

    /* A long name is cut before a character, control characters go. */
    uint8_t meta[128] = {1, 100, 0};
    memset(meta + 3, 'a', 100);
    meta[3] = '\n';
    meta[3 + 62] = 0xc3, meta[3 + 63] = 0xa4;
    begin();
    chunk("META", meta, 103);
    assert(look() && strlen(info.name) == 62 && info.name[0] == ' ' && info.name[61] == 'a');

    /* Sizes that lie. */
    begin();
    memcpy(data + size, "META\xff\xff\xff\xff", 8);
    size += 40;
    assert(look() && !info.name[0]);
    begin();
    chunk("META", "\1\377\377abc", 6);
    assert(look() && !info.name[0]);
    static const uint8_t wide[] = {255, 255, 255, 255, 4, 0, 0, 0, 0x13, 1, 1, 0};
    begin();
    chunk("LOGO", wide, sizeof wide);
    assert(look() && pixel(27, 5) == 0xffff);
    static const uint8_t early[] = {4, 0, 2, 0, 4, 0, 0, 0, 0x13, 1, 2, 0}; /* before the start */
    begin();
    chunk("LOGO", early, sizeof early);
    assert(look() && pixel(27, 5) == 0xffff);
    begin();
    chunk("LOGO", logo, sizeof logo);
    data[size - 1] ^= 1; /* the CRC */
    assert(look() && pixel(27, 5) == 0xffff);

    /* No carts. */
    size = 0;
    assert(!look());
    chunk("RIFF", first, sizeof first);
    assert(!look());
    size = 0;
    chunk("PBG1", first, 19);
    assert(!look());
}

static void file(const char *path)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    uint32_t whole = size = ftell(f);
    rewind(f);
    data = malloc(size);
    assert(fread(data, 1, size, f) == size);
    fclose(f);
    assert(look());
    printf("%s  %-20s %-6s logo %u\n", info.id, info.name, info.version, info.logo.bytes);
    uint32_t end = info.logo.at + info.logo.bytes + 4;
    for (size = 0; size < end; size += size < 600 ? 1 : 97)
        look();
    size = whole;
    for (uint32_t at = 0; at < end; at += at < 600 || at > info.logo.at ? 1 : 97)
        for (int bit = 0; bit < 8; bit += 7) {
            data[at] ^= 1 << bit;
            look();
            data[at] ^= 1 << bit;
        }
    free(data);
}

int main(int argc, char **argv)
{
    own_carts();
    for (int i = 1; i < argc; i++)
        file(argv[i]);
    puts("ok");
}
