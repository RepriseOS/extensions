/* SPDX-License-Identifier: GPL-3.0-only */

/* A cart is chunks: a tag of four letters, the payload's size, the payload,
 * its CRC-32; numbers little-endian. PBG1 comes first and holds the id. META
 * holds texts, each a tag byte and a 16-bit length before it. LOGO is a
 * picture of palette indices packed as an LZ4 block, in the colours of the
 * first palette in PALS, or the engine's own 16. */

#include "cart.h"

#include "rv_libc.h"

#define CHUNK_HEADER 8
#define CHUNK_CRC 4
#define CHUNKS_MOST 4096
#define ID_AT 12 /* in PBG1 */
#define HEADER_BYTES 20
#define LOGO_SIDE 44
#define LOGO_HEADER 8

enum { TEXT_NAME = 1, TEXT_VERSION = 3 };

static uint32_t word(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t half(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static uint32_t crc32(const uint8_t *data, uint32_t bytes)
{
    uint32_t crc = ~0u;
    while (bytes--) {
        crc ^= *data++;
        for (int i = 0; i < 8; i++)
            crc = crc >> 1 ^ (0xedb88320 & -(crc & 1));
    }
    return ~crc;
}

/* Copies a text of `bytes` bytes, cut before a character that does not fit;
 * control characters become spaces. */
static void copy_text(char *out, unsigned capacity, const uint8_t *text, uint32_t bytes)
{
    if (bytes >= capacity) {
        bytes = capacity - 1;
        while (bytes && (text[bytes] & 0xc0) == 0x80)
            bytes--;
    }
    for (uint32_t i = 0; i < bytes; i++)
        out[i] = text[i] < ' ' || text[i] == 0x7f ? ' ' : text[i];
    out[bytes] = 0;
}

static void read_texts(const struct cart_file *file, const struct cart_chunk *meta,
                       struct cart_info *info)
{
    uint8_t text[64];
    uint32_t at = 0;
    while (meta->bytes - at >= 3) {
        uint8_t head[3];
        if (!file->read(file->ctx, meta->at + at, head, sizeof head))
            return;
        uint32_t bytes = half(head + 1);
        at += sizeof head;
        if (bytes > meta->bytes - at)
            return;
        /* One byte more than a name holds, so copy_text sees where to cut. */
        uint32_t taken = bytes < sizeof text ? bytes : sizeof text;
        if (head[0] == TEXT_NAME || head[0] == TEXT_VERSION) {
            if (!file->read(file->ctx, meta->at + at, text, taken))
                return;
            if (head[0] == TEXT_NAME)
                copy_text(info->name, sizeof info->name, text, taken);
            else
                copy_text(info->version, sizeof info->version, text, taken);
        }
        at += bytes;
    }
}

int cart_read_info(const struct cart_file *file, struct cart_info *info)
{
    static const char digits[] = "0123456789abcdef";
    uint8_t head[CHUNK_HEADER], start[HEADER_BYTES], crc[CHUNK_CRC];
    uint32_t at = 0;
    memset(info, 0, sizeof *info);
    for (unsigned i = 0; i < CHUNKS_MOST && !info->logo.bytes; i++) {
        if (file->bytes - at < CHUNK_HEADER + CHUNK_CRC ||
            !file->read(file->ctx, at, head, sizeof head))
            break;
        struct cart_chunk chunk = {.at = at + CHUNK_HEADER, .bytes = word(head + 4)};
        if (chunk.bytes > file->bytes - at - CHUNK_HEADER - CHUNK_CRC)
            break;
        at = chunk.at + chunk.bytes + CHUNK_CRC;
        if (i == 0) {
            if (memcmp(head, "PBG1", 4) != 0 || chunk.bytes < HEADER_BYTES ||
                !file->read(file->ctx, chunk.at, start, sizeof start))
                return 0;
            for (unsigned k = 0; k < CART_ID_BYTES - 1; k++)
                info->id[k] = digits[start[ID_AT + k / 2] >> (k & 1 ? 0 : 4) & 15];
            continue;
        }
        struct cart_chunk *kept = memcmp(head, "PALS", 4) == 0   ? &info->palettes
                                  : memcmp(head, "LOGO", 4) == 0 ? &info->logo
                                                                 : NULL;
        if (kept) {
            if (!file->read(file->ctx, chunk.at + chunk.bytes, crc, sizeof crc))
                break;
            chunk.crc = word(crc);
            *kept = chunk;
        } else if (memcmp(head, "META", 4) == 0) {
            read_texts(file, &chunk, info);
        }
    }
    return info->id[0] != 0;
}

/* Reads a length that goes on in further bytes; 0 past the end. */
static int long_length(const uint8_t **in, const uint8_t *end, uint32_t *length)
{
    uint8_t more = 255;
    while (more == 255) {
        if (*in == end)
            return 0;
        more = *(*in)++;
        *length += more;
    }
    return 1;
}

/* An LZ4 block into exactly `bytes` bytes. */
static int unpack(const uint8_t *in, uint32_t packed, uint8_t *out, uint32_t bytes)
{
    const uint8_t *end = in + packed;
    uint32_t at = 0;
    while (in < end) {
        uint32_t token = *in++, literals = token >> 4, match = token & 15;
        if (literals == 15 && !long_length(&in, end, &literals))
            return 0;
        if (literals > (uint32_t)(end - in) || literals > bytes - at)
            return 0;
        memcpy(out + at, in, literals);
        in += literals;
        at += literals;
        if (in == end)
            break;
        if (end - in < 2)
            return 0;
        uint32_t back = half(in);
        in += 2;
        if (match == 15 && !long_length(&in, end, &match))
            return 0;
        match += 4;
        if (!back || back > at || match > bytes - at)
            return 0;
        for (; match; match--, at++)
            out[at] = out[at - back];
    }
    return at == bytes;
}

static int read_chunk(const struct cart_file *file, const struct cart_chunk *chunk, uint8_t *out)
{
    return chunk->bytes && chunk->bytes <= CART_LOGO_MOST &&
           file->read(file->ctx, chunk->at, out, chunk->bytes) &&
           crc32(out, chunk->bytes) == chunk->crc;
}

static uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
}

static void put(uint8_t *icon, unsigned x, unsigned y, uint16_t colour)
{
    uint8_t *pixel = icon + 16 + (y * CART_ICON_ROW + x) * 2;
    pixel[0] = colour & 0xff;
    pixel[1] = colour >> 8;
}

/* A joystick on a plain tile. */
static void plain_icon(uint8_t *icon)
{
    static const uint16_t rows[11] = {0x070, 0x0f8, 0x0f8, 0x070, 0x020, 0x020,
                                      0x020, 0x3fe, 0x7ff, 0x7ff, 0x3fe};
    for (unsigned y = 0; y < CART_ICON_SIDE; y++)
        for (unsigned x = 0; x < CART_ICON_SIDE; x++) {
            unsigned column = (x - 5) / 4, row = (y - 5) / 4; /* past 10 in the margin */
            int lit = column < 11 && row < 11 && rows[row] >> (10 - column) & 1;
            put(icon, x, y, lit ? 0xffff : 0x2945);
        }
}

struct logo {
    const uint8_t *pixels, *colours;
    uint32_t width, height, count;
};

/* The part of icon pixel `at` that logo pixel `from` covers, both on a line of
 * CART_ICON_SIDE * side steps. */
static uint32_t overlap(unsigned from, unsigned at, uint32_t side)
{
    uint32_t start = from * CART_ICON_SIDE, end = start + CART_ICON_SIDE;
    if (start < at * side)
        start = at * side;
    if (end > (at + 1) * side)
        end = (at + 1) * side;
    return end - start;
}

/* One pixel of the icon: the average of the logo below it, scaled so that its
 * longer side fills the icon. The edges of the shorter side go on outwards. */
static uint16_t scaled(const struct logo *logo, unsigned x, unsigned y)
{
    uint32_t side = logo->width > logo->height ? logo->width : logo->height;
    uint32_t sum[3] = {0, 0, 0}, left = (side - logo->width) / 2, top = (side - logo->height) / 2;
    for (unsigned v = y * side / CART_ICON_SIDE; v * CART_ICON_SIDE < (y + 1) * side; v++)
        for (unsigned u = x * side / CART_ICON_SIDE; u * CART_ICON_SIDE < (x + 1) * side; u++) {
            uint32_t column = u < left ? 0 : u - left, row = v < top ? 0 : v - top;
            column = column < logo->width ? column : logo->width - 1;
            row = row < logo->height ? row : logo->height - 1;
            unsigned index = logo->pixels[row * logo->width + column];
            uint32_t share = overlap(u, x, side) * overlap(v, y, side);
            for (unsigned c = 0; index < logo->count && c < 3; c++)
                sum[c] += share * logo->colours[index * 3 + c];
        }
    uint32_t all = side * side;
    return rgb565(sum[0] / all, sum[1] / all, sum[2] / all);
}

static int draw_logo(const struct cart_file *file, const struct cart_info *info, uint8_t *work,
                     uint8_t *icon)
{
    /* The engine's own palette (core_draw.c), for a cart without one. */
    static const uint8_t own[16][3] = {
        {0x00, 0x00, 0x00}, {0x1a, 0x22, 0x44}, {0x6b, 0x2a, 0x5e}, {0x0f, 0x66, 0x40},
        {0x8a, 0x52, 0x36}, {0x4f, 0x4a, 0x52}, {0xb8, 0xb4, 0xbc}, {0xf6, 0xf2, 0xea},
        {0xe8, 0x30, 0x4a}, {0xf5, 0x96, 0x2a}, {0xf8, 0xe4, 0x3c}, {0x3c, 0xd2, 0x50},
        {0x2f, 0x9c, 0xf0}, {0x7e, 0x7a, 0xa8}, {0xf2, 0x7a, 0xb4}, {0xf9, 0xc8, 0x9a}};
    uint8_t *logo = work, *palettes = work + CART_LOGO_MOST;
    uint8_t *pixels = palettes + CART_LOGO_MOST;
    const uint8_t *colours = own[0];
    uint32_t count = 16;

    if (info->logo.bytes < LOGO_HEADER || !read_chunk(file, &info->logo, logo))
        return 0;
    uint32_t width = half(logo), height = half(logo + 2), packed = word(logo + 4);
    if (!width || !height || width > LOGO_SIDE || height > LOGO_SIDE ||
        packed > info->logo.bytes - LOGO_HEADER ||
        !unpack(logo + LOGO_HEADER, packed, pixels, width * height))
        return 0;
    /* The number of palettes, then of each its colour count and colours. */
    if (info->palettes.bytes > 3) {
        if (!read_chunk(file, &info->palettes, palettes) || !palettes[0])
            return 0;
        count = half(palettes + 1);
        colours = palettes + 3;
        if (!count || count > 256 || count * 3 > info->palettes.bytes - 3)
            return 0;
    }
    struct logo picture = {pixels, colours, width, height, count};
    for (unsigned y = 0; y < CART_ICON_SIDE; y++)
        for (unsigned x = 0; x < CART_ICON_SIDE; x++)
            put(icon, x, y, scaled(&picture, x, y));
    return 1;
}

void cart_make_icon(const struct cart_file *file, const struct cart_info *info, uint8_t *work,
                    uint8_t icon[CART_ICON_BYTES])
{
    memset(icon, 0, CART_ICON_BYTES);
    icon[0] = icon[4] = CART_ICON_SIDE;
    icon[8] = CART_ICON_ROW * 2;
    memcpy(icon + 12, "565L", 4);
    if (!draw_logo(file, info, work, icon))
        plain_icon(icon);
}
