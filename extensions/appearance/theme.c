/* SPDX-License-Identifier: GPL-3.0-only */

#include "theme.h"
#include "crc.h"
#include "ext.h"
#include "font_source.h"
#include "fonts.h"
#include "pixel.h"
#include "rv_libc.h"
#include <stddef.h>

#define FOLDER "content:Themes"
#define SUFFIX ".rvt"
/* The id of the built-in theme, which is the asset's name; a file of that
 * name in the folder is ignored. */
#define RESERVED_ID "classic"

static int id_valid(const char *id)
{
    uint32_t n = 0;
    for (; n < RVT_ID_BYTES && id[n]; n++) {
        char c = id[n];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              (n && (c == '_' || c == '-'))))
            return 0;
    }
    if (!n || n > RVT_ID_BYTES - 1)
        return 0;
    for (; n < RVT_ID_BYTES; n++)
        if (id[n])
            return 0;
    return !!memcmp(id, RESERVED_ID, sizeof RESERVED_ID);
}

/* Printable UTF-8 up to the first NUL, zeros after it. */
static int name_valid(const uint8_t *text, uint32_t size)
{
    uint32_t at = 0;
    if (!text[0])
        return 0;
    while (at < size && text[at]) {
        uint32_t cp = text[at++], tails = 0, minimum = 0;
        if (cp >= 0xc2 && cp <= 0xdf)
            cp &= 31, tails = 1, minimum = 0x80;
        else if (cp >= 0xe0 && cp <= 0xef)
            cp &= 15, tails = 2, minimum = 0x800;
        else if (cp >= 0xf0 && cp <= 0xf4)
            cp &= 7, tails = 3, minimum = 0x10000;
        else if (cp >= 0x80)
            return 0;
        if (tails > size - at)
            return 0;
        while (tails--) {
            uint32_t c = text[at++];
            if ((c & 0xc0) != 0x80)
                return 0;
            cp = cp << 6 | (c & 63);
        }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) ||
            cp < 32 || cp == 127)
            return 0;
    }
    if (at == size)
        return 0;
    for (; at < size; at++)
        if (text[at])
            return 0;
    return 1;
}

/* The header and its section table. */
static uint32_t header_bytes(const uint8_t *header)
{
    return RVT_HEADER_BYTES + le16(header + RVT_HEADER_SECTIONS) * RVT_SECTION_BYTES;
}

/* The header's fields checked: magic, version, section count, checksum,
 * fingerprint and name. The id is the caller's to compare. */
static int header_valid(const uint8_t *header)
{
    uint8_t zero[4] = {0};
    uint32_t sections = le16(header + RVT_HEADER_SECTIONS);
    if (le32(header + RVT_HEADER_MAGIC) != RVT_MAGIC ||
        le16(header + RVT_HEADER_VERSION) != RVT_VERSION || !sections ||
        sections > RVT_SECTIONS_MAX)
        return 0;
    uint32_t computed = crc32_update(0xffffffffu, header, RVT_HEADER_CRC);
    computed = crc32_update(computed, zero, 4);
    computed = ~crc32_update(computed, header + RVT_HEADER_CRC + 4,
                             header_bytes(header) - RVT_HEADER_CRC - 4);
    return computed == le32(header + RVT_HEADER_CRC) &&
           !memcmp(header + RVT_HEADER_FINGERPRINT, catalog_fingerprint(),
                   RVT_FINGERPRINT_BYTES) &&
           name_valid(header + RVT_HEADER_NAME, RVT_NAME_BYTES);
}

/* The header and its table, at most RVT_HEADER_MAX_BYTES. A file is longer
 * than that: a pack alone is. */
static int header_load(struct rv_file *file, uint8_t *header)
{
    return rv_file_seek(self, file, 0) == RV_OK &&
           read_exact(file, header, RVT_HEADER_MAX_BYTES);
}

static int header_read(struct rv_file *file, uint8_t *header)
{
    return header_load(file, header) && header_valid(header);
}

/* The place of the section whose name hashes to `name` from a checked header:
 * 0 when the file has none, or the table puts it before its own end or off a
 * word, or it is not stored as it is. Sections of other names are skipped. */
static int section_find(const uint8_t *header, uint32_t name, struct section *place)
{
    const uint8_t *entry = header + RVT_HEADER_BYTES;
    for (uint32_t n = le16(header + RVT_HEADER_SECTIONS); n;
         n--, entry += RVT_SECTION_BYTES) {
        if (le32(entry + RVT_SECTION_NAME) != name)
            continue;
        place->offset = le32(entry + RVT_SECTION_OFFSET);
        place->bytes = le32(entry + RVT_SECTION_STORED);
        place->crc = le32(entry + RVT_SECTION_CRC);
        return entry[RVT_SECTION_KIND] == RVT_SECTION_DATA &&
               entry[RVT_SECTION_CODEC] == RVT_CODEC_RAW &&
               !le16(entry + RVT_SECTION_ZERO) &&
               le32(entry + RVT_SECTION_SIZE) == place->bytes &&
               place->offset % 4 == 0 && place->offset >= header_bytes(header) &&
               place->bytes && place->bytes <= 0xffffffffu - place->offset;
    }
    return 0;
}

/* The light or dark pack's place from a checked header. */
static int pack_place(const uint8_t *header, int dark, struct section *pack)
{
    return section_find(header, dark ? RVT_HASH_DARK : RVT_HASH_LIGHT, pack) &&
           pack->bytes >= RVT_PACK_HEADER_BYTES + RVT_STYLE_BYTES;
}

/* The glass of an appearance from a checked header; a theme may have none. */
static void glass_place(const uint8_t *header, int dark, struct section *glass)
{
    if (!section_find(header, dark ? RVT_HASH_DARK_GLASS : RVT_HASH_LIGHT_GLASS, glass))
        memset(glass, 0, sizeof *glass);
}

/* The place of font `font` (0 regular, 1 bold) from a checked header. */
static int font_place(const uint8_t *header, uint32_t font, struct section *place)
{
    return section_find(header,
                        font == FONT_BOLD ? RVT_HASH_FONT_BOLD : RVT_HASH_FONT_REGULAR,
                        place) &&
           place->bytes <= RVT_FONT_MAX;
}

/* A checked header of theme `id` into `look`, or 0 for another id. */
static int header_look(const uint8_t *header, const char *id, struct look *look)
{
    struct section place;
    uint32_t light = pack_place(header, 0, &place),
             dark = pack_place(header, 1, &place);
    if (memcmp(header + RVT_HEADER_ID, id, RVT_ID_BYTES) || !(light | dark))
        return 0;
    memset(look, 0, sizeof *look);
    memcpy(look->id, header + RVT_HEADER_ID, RVT_ID_BYTES);
    memcpy(look->name, header + RVT_HEADER_NAME, RVT_NAME_BYTES);
    look->appearances = light * RVT_APPEARANCE_LIGHT | dark * RVT_APPEARANCE_DARK;
    for (uint32_t font = 0; font < FONT_COUNT; font++)
        look->fonts |= (uint32_t)font_place(header, font, &place) << font;
    if (font_family(header))
        look->fonts = 1u << FONT_REGULAR | 1u << FONT_BOLD;
    look->header_crc = le32(header + RVT_HEADER_CRC);
    return 1;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
}

/* The id a file name stands for: its stem in lower case, since FAT may return
 * short names in capitals; 0 for another suffix or a stem that is no id. */
static int stem_id(const char *entry, char id[RVT_ID_BYTES])
{
    uint32_t n = 0;
    while (entry[n])
        n++;
    if (n < sizeof SUFFIX || n - (sizeof SUFFIX - 1) > RVT_ID_BYTES - 1)
        return 0;
    for (uint32_t i = 0; i < sizeof SUFFIX - 1; i++)
        if (lower(entry[n - (sizeof SUFFIX - 1) + i]) != SUFFIX[i])
            return 0;
    n -= sizeof SUFFIX - 1;
    memset(id, 0, RVT_ID_BYTES);
    for (uint32_t i = 0; i < n; i++)
        id[i] = lower(entry[i]);
    return id_valid(id);
}

static void path_of(const char *id, char *path)
{
    memcpy(path, FOLDER "/", sizeof FOLDER);
    uint32_t n = sizeof FOLDER;
    while (*id)
        path[n++] = *id++;
    memcpy(path + n, SUFFIX, sizeof SUFFIX);
}

static int theme_file_open(const char *id, struct rv_file **file)
{
    char path[sizeof FOLDER + RVT_ID_BYTES + sizeof SUFFIX];
    path_of(id, path);
    return rv_file_open(self, path, RV_FILE_READ, file) == RV_OK;
}

int look_file_open(const struct look *look, struct rv_file **file)
{
    if (look->id[0])
        return id_valid(look->id) && theme_file_open(look->id, file);
    return rv_file_open(self, "asset:" RESERVED_ID, RV_FILE_READ, file) == RV_OK;
}

int look_header_place(const uint8_t *header, struct look *look, struct section *pack)
{
    if (!header_valid(header) ||
        (look->id[0] && memcmp(header + RVT_HEADER_ID, look->id, RVT_ID_BYTES)))
        return 0;
    look->header_crc = le32(header + RVT_HEADER_CRC);
    glass_place(header, look->dark, &look->glass);
    return pack_place(header, look->dark, pack);
}

int look_pack_place(struct rv_file *file, struct look *look, struct section *pack)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    return header_read(file, header) && look_header_place(header, look, pack);
}

int theme_font(const char *source, uint32_t font, struct rv_file **file,
               struct section *place)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    const char *family = NULL;
    if (source[0] == '@')
        return font_asset(source, font, header, file, place);
    if (source[0] == '/')
        return font_folder_font(source, font, header, file, place);
    if (!source[0] || !id_valid(source) || !theme_file_open(source, file))
        return 0;
    if (header_read(*file, header) &&
        !memcmp(header + RVT_HEADER_ID, source, RVT_ID_BYTES)) {
        if (font_place(header, font, place))
            return 1;
        family = font_family(header);
    }
    rv_file_close(self, *file);
    return family && font_asset(family, font, header, file, place);
}

/* A regular font cut from a variable one can keep the name of its default
 * weight. */
static void weight_drop(char *name)
{
    static const char *const weights[] = {" Thin", " ExtraLight", " Light"};
    size_t n = strlen(name);
    for (uint32_t i = 0; i < sizeof weights / sizeof *weights; i++) {
        size_t w = strlen(weights[i]);
        if (n > w && !strcmp(name + n - w, weights[i])) {
            name[n - w] = 0;
            return;
        }
    }
}

int theme_font_name(const char *id, char *out)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    struct rv_file *file;
    struct section place;
    int named = 0;
    if (!id_valid(id) || !theme_file_open(id, &file))
        return 0;
    if (header_read(file, header) &&
        !memcmp(header + RVT_HEADER_ID, id, RVT_ID_BYTES)) {
        const char *family = font_family(header);
        if (font_place(header, FONT_REGULAR, &place)) {
            named = font_family_read(file, place.offset, header, out);
            if (named)
                weight_drop(out);
        } else if (family) {
            for (uint32_t i = 0; i < FONT_BUNDLED; i++)
                if (!strcmp(font_bundled[i], family))
                    rv_copy_utf8(out, RVT_NAME_BYTES,
                                 rv_text(self, font_labels[FONT_FIRST_BUNDLED + i]));
            named = 1;
        }
    }
    rv_file_close(self, file);
    return named;
}

int theme_file_matches(const char *id, uint32_t crc)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    struct rv_file *file;
    if (!theme_file_open(id, &file))
        return 0;
    int same = header_read(file, header) && le32(header + RVT_HEADER_CRC) == crc;
    rv_file_close(self, file);
    return same;
}

static int count_entry(const char *entry, int is_folder, void *arg)
{
    char id[RVT_ID_BYTES];
    if (!is_folder && stem_id(entry, id))
        ++*(uint32_t *)arg;
    return 1;
}

uint32_t theme_count(void)
{
    uint32_t n = 0;
    rv_file_list(self, FOLDER, count_entry, &n);
    return n;
}

struct scan {
    struct theme_entry *out;
    uint32_t capacity, count;
    int overflow;
};

/* Collects ids in order while the folder is listed; files are opened after. */
static int collect(const char *entry, int is_folder, void *arg)
{
    struct scan *s = arg;
    char id[RVT_ID_BYTES];
    if (is_folder || !stem_id(entry, id))
        return 1;
    uint32_t at = s->count;
    while (at && memcmp(s->out[at - 1].id, id, RVT_ID_BYTES) > 0)
        at--;
    if (at && !memcmp(s->out[at - 1].id, id, RVT_ID_BYTES))
        return 1;
    if (s->count == s->capacity) {
        s->overflow = 1;
        if (at == s->capacity)
            return 1;
        s->count--;
    }
    memmove(s->out + at + 1, s->out + at, (s->count - at) * sizeof *s->out);
    memcpy(s->out[at].id, id, RVT_ID_BYTES);
    s->count++;
    return 1;
}

uint32_t theme_scan(struct theme_entry *out, uint32_t capacity, int *overflow)
{
    struct scan s = {out, capacity, 0, 0};
    struct look look;
    struct rv_file *file;
    uint8_t header[RVT_HEADER_MAX_BYTES];
    rv_file_list(self, FOLDER, collect, &s);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < s.count; i++) {
        if (!theme_file_open(out[i].id, &file))
            continue;
        int ok = header_read(file, header) && header_look(header, out[i].id, &look);
        rv_file_close(self, file);
        if (!ok)
            continue;
        memcpy(out[kept].id, look.id, RVT_ID_BYTES);
        memcpy(out[kept].name, look.name, RVT_NAME_BYTES);
        kept++;
    }
    *overflow = s.overflow;
    return kept;
}

enum theme_result theme_header(const uint8_t *header, const char *id, int dark,
                               struct look *look, struct section *pack)
{
    enum theme_result result = THEME_OK;
    if (!header_valid(header) || !header_look(header, id, look))
        return THEME_UNAVAILABLE;
    if (!(look->appearances & (dark ? RVT_APPEARANCE_DARK : RVT_APPEARANCE_LIGHT))) {
        dark = !dark;
        result = THEME_NOT_IN_APPEARANCE;
    }
    look->dark = dark;
    glass_place(header, dark, &look->glass);
    return pack_place(header, dark, pack) ? result : THEME_UNAVAILABLE;
}

enum theme_result theme_open(const char *id, int dark, struct rv_file **file,
                             struct look *look, struct section *pack)
{
    uint8_t header[RVT_HEADER_MAX_BYTES];
    enum theme_result result = THEME_UNAVAILABLE;
    *file = NULL;
    if (!id_valid(id) || !theme_file_open(id, file))
        return THEME_UNAVAILABLE;
    if (header_load(*file, header))
        result = theme_header(header, id, dark, look, pack);
    if (result != THEME_UNAVAILABLE)
        return result;
    rv_file_close(self, *file);
    *file = NULL;
    return THEME_UNAVAILABLE;
}
