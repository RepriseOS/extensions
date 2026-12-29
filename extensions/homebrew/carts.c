/* SPDX-License-Identifier: GPL-3.0-only */

#include "carts.h"

#include "cart.h"
#include "osos-2.0.5.h"
#include "packages.h"
#include "rv_libc.h"

#define ID_PREFIX "pbg-"
_Static_assert(CART_LISTED_ID_BYTES == sizeof ID_PREFIX - 1 + CART_ID_BYTES, "the id fits");
#define CARTS_MOST 512
#define PATH_BYTES 308 /* a content folder and a long file name */

struct cart {
    char id[CART_LISTED_ID_BYTES];
    uint32_t icon; /* changes with the logo */
    const char *file;
};

struct carts {
    unsigned count;
    struct cart cart[];
};

static int small_letter(char c)
{
    return (unsigned char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
}

int is_cart_name(const char *name)
{
    static const char extension[] = ".pbg";
    unsigned n = strlen(name), k = sizeof extension - 1;
    if (name[0] == '.' || n <= k)
        return 0;
    for (unsigned i = 0; i < k; i++)
        if (small_letter(name[n - k + i]) != extension[i])
            return 0;
    return 1;
}

/* The first call of a scan counts the names, the second copies them. */
struct names {
    unsigned count, bytes;
    struct carts *carts;
    char *text;
};

static int count_name(const char *name, int is_folder, void *arg)
{
    struct names *names = arg;
    if (is_folder || !is_cart_name(name) || names->count == CARTS_MOST)
        return 1;
    names->count++;
    names->bytes += strlen(name) + 1;
    return 1;
}

static int copy_name(const char *name, int is_folder, void *arg)
{
    struct names *names = arg;
    unsigned n = strlen(name) + 1;
    if (is_folder || !is_cart_name(name) || names->carts->count == names->count ||
        n > names->bytes)
        return 1;
    memcpy(names->text, name, n);
    names->carts->cart[names->carts->count++].file = names->text;
    names->text += n;
    names->bytes -= n;
    return 1;
}

struct reader {
    rv_extension_handle self;
    struct rv_file *file;
};

static int read_file(void *ctx, uint32_t at, void *out, uint32_t bytes)
{
    struct reader *reader = ctx;
    uint32_t got = 0;
    return rv_file_seek(reader->self, reader->file, at) == RV_OK &&
           rv_file_read(reader->self, reader->file, out, bytes, &got) == RV_OK && got == bytes;
}

static void icon_name(const struct cart *cart, char name[CART_ICON_NAME_BYTES])
{
    rv_format(name, CART_ICON_NAME_BYTES, "%s-%08lx.raw.lcd5", cart->id,
              (unsigned long)cart->icon);
}

static int icon_path(char path[PATH_BYTES], const char *icons, const char *name)
{
    return rv_format(path, PATH_BYTES, "cache:%s/%s", icons, name) < PATH_BYTES - 1;
}

/* 1 when the icon is there and whole. */
static int icon_kept(rv_extension_handle self, const char *path)
{
    struct rv_file *file;
    uint32_t bytes = 0;
    if (rv_file_open(self, path, RV_FILE_READ, &file) != RV_OK)
        return 0;
    if (rv_file_size(self, file, &bytes) != RV_OK)
        bytes = 0;
    rv_file_close(self, file);
    return bytes == CART_ICON_BYTES;
}

/* Writes the icon of a cart that has none yet. */
static void make_icon(rv_extension_handle self, const char *icons, const struct cart *cart,
                      const struct cart_file *source, const struct cart_info *info)
{
    char name[CART_ICON_NAME_BYTES], path[PATH_BYTES];
    struct rv_file *file;
    icon_name(cart, name);
    if (!icon_path(path, icons, name) || icon_kept(self, path))
        return;
    uint8_t *icon = rv_alloc(self, CART_ICON_BYTES + CART_WORK_BYTES);
    if (!icon)
        return;
    cart_make_icon(source, info, icon + CART_ICON_BYTES, icon);
    rv_file_delete(self, path);
    if (rv_file_open(self, path, RV_FILE_WRITE, &file) == RV_OK) {
        rv_file_write(self, file, icon, CART_ICON_BYTES);
        rv_file_close(self, file);
    }
    rv_free(self, icon);
}

/* The first file of the icons folder that belongs to no listed cart. */
struct unused {
    const struct carts *carts;
    char name[CART_ICON_NAME_BYTES];
};

static int find_unused(const char *name, int is_folder, void *arg)
{
    struct unused *unused = arg;
    char used[CART_ICON_NAME_BYTES];
    unsigned n = strlen(name);
    if (is_folder || n < CART_LISTED_ID_BYTES || n >= sizeof unused->name)
        return 1;
    for (unsigned i = 0; i < carts_count(unused->carts); i++) {
        const struct cart *cart = &unused->carts->cart[i];
        if (memcmp(name, cart->id, sizeof cart->id - 1) != 0)
            continue;
        icon_name(cart, used);
        if (strcmp(used, name) == 0)
            return 1;
    }
    memcpy(unused->name, name, n + 1);
    return 0;
}

/* Deletes the icons of carts that are gone or have another logo now. */
static void drop_unused_icons(rv_extension_handle self, const char *icons,
                              const struct carts *carts)
{
    char folder[PATH_BYTES], path[PATH_BYTES];
    rv_format(folder, sizeof folder, "cache:%s", icons);
    for (unsigned i = 0; i < CARTS_MOST; i++) {
        struct unused unused = {.carts = carts};
        rv_file_list(self, folder, find_unused, &unused);
        if (!unused.name[0] || !icon_path(path, icons, unused.name) ||
            rv_file_delete(self, path) != RV_OK)
            return;
    }
}

/* Adds an entry as Apple's scan does for a package: the list owns it, the
 * strings are copied. */
static void add_entry(void *list, const char *icons, const struct cart *cart,
                      const struct cart_info *info)
{
    char icon[CART_ICON_NAME_BYTES], path[PATH_BYTES];
    uint32_t words[6][NativeString_bytes / sizeof(uint32_t)];
    uint32_t localized[GameLocalizedNames_bytes / sizeof(uint32_t)];
    char title[sizeof info->name];
    struct NativeString *name = (struct NativeString *)words[0];
    struct NativeString *id = (struct NativeString *)words[1];
    struct NativeString *version = (struct NativeString *)words[2];
    struct NativeString *data = (struct NativeString *)words[3];
    struct NativePath *package = (struct NativePath *)words[4];
    struct NativePath *artwork = (struct NativePath *)words[5];
    _Static_assert(NativePath_bytes <= NativeString_bytes, "a path fits a string's words");

    void *entry = Runtime_OperatorNew(GameListEntry_bytes);
    if (!entry)
        return;
    icon_name(cart, icon);
    rv_format(path, sizeof path, CACHE_FOLDER "%s/%s", icons, icon);
    memcpy(title, info->name, sizeof title);
    if (!title[0]) { /* the file name without its extension */
        unsigned n = strlen(cart->file) - strlen(".pbg");
        if (n >= sizeof title)
            for (n = sizeof title - 1; n && (cart->file[n] & 0xc0) == 0x80; n--)
                ;
        memcpy(title, cart->file, n);
        title[n] = 0;
    }
    NativeString_InitUtf8(name, title);
    NativeString_InitUtf8(id, cart->id);
    NativeString_InitUtf8(version, info->version[0] ? info->version : "1.0");
    NativeString_InitUtf8(data, cart->id);
    NativePath_InitEmpty(package);
    NativePath_InitUtf8(artwork, path);
    GameLocalizedNames_Construct(localized);
    entry = GameListEntry_Construct(entry, name, package, id, artwork, version, data, localized,
                                    GameStorage_Disk);
    GameList_Add(list, &entry);
    GameLocalizedNames_Destroy(localized);
    NativePath_Destroy(artwork);
    NativePath_Destroy(package);
    NativeString_Destroy(data);
    NativeString_Destroy(version);
    NativeString_Destroy(id);
    NativeString_Destroy(name);
}

/* Opens and reads a cart; 0 for a file that is none. */
static int read_cart(rv_extension_handle self, const char *content, struct cart *cart,
                     struct reader *reader, struct cart_file *source, struct cart_info *info)
{
    char path[PATH_BYTES];
    if (rv_format(path, sizeof path, "content:%s/%s", content, cart->file) >= sizeof path - 1 ||
        rv_file_open(self, path, RV_FILE_READ, &reader->file) != RV_OK)
        return 0;
    *source = (struct cart_file){.read = read_file, .ctx = reader};
    if (rv_file_size(self, reader->file, &source->bytes) == RV_OK &&
        cart_read_info(source, info)) {
        rv_format(cart->id, sizeof cart->id, ID_PREFIX "%s", info->id);
        cart->icon = info->logo.crc ^ (info->palettes.crc << 1 | info->palettes.crc >> 31);
        return 1;
    }
    rv_file_close(self, reader->file);
    return 0;
}

static int compare_names(const char *a, const char *b)
{
    for (;; a++, b++) {
        const int x = small_letter(*a), y = small_letter(*b);
        if (x != y || !x)
            return x - y;
    }
}

/* 1 when an earlier cart of the list has the same id: a second copy. */
static int is_copy(const struct carts *carts, unsigned listed, const char *id)
{
    for (unsigned i = 0; i < listed; i++)
        if (strcmp(carts->cart[i].id, id) == 0)
            return 1;
    return 0;
}

/* By file name, capitals as small letters. */
static void sort(struct carts *carts)
{
    for (unsigned i = 1; i < carts->count; i++) {
        const struct cart cart = carts->cart[i];
        unsigned at = i;
        for (; at && compare_names(carts->cart[at - 1].file, cart.file) > 0; at--)
            carts->cart[at] = carts->cart[at - 1];
        carts->cart[at] = cart;
    }
}

struct carts *carts_scan(rv_extension_handle self, void *list, const char *content,
                         const char *icons)
{
    struct names names = {0};
    content_list(self, content, count_name, &names);
    if (!names.count) {
        if (list)
            drop_unused_icons(self, icons, NULL);
        return NULL;
    }
    struct carts *carts =
        rv_alloc(self, sizeof *carts + names.count * sizeof carts->cart[0] + names.bytes);
    if (!carts)
        return NULL;
    carts->count = 0;
    names.carts = carts;
    names.text = (char *)&carts->cart[names.count];
    content_list(self, content, copy_name, &names);
    sort(carts);

    unsigned found = carts->count, listed = 0;
    for (unsigned i = 0; i < found; i++) {
        struct cart cart = carts->cart[i];
        struct reader reader = {.self = self};
        struct cart_file source;
        struct cart_info info;
        if (!read_cart(self, content, &cart, &reader, &source, &info))
            continue;
        if (!is_copy(carts, listed, cart.id)) {
            if (list) {
                make_icon(self, icons, &cart, &source, &info);
                add_entry(list, icons, &cart, &info);
            }
            carts->cart[listed++] = cart;
        }
        rv_file_close(self, reader.file);
    }
    carts->count = listed;
    if (list)
        drop_unused_icons(self, icons, carts);
    return carts;
}

unsigned carts_count(const struct carts *carts)
{
    return carts ? carts->count : 0;
}

static const struct cart *find(const struct carts *carts, const char *id)
{
    if (!carts || !id || memcmp(id, ID_PREFIX, sizeof ID_PREFIX - 1) != 0)
        return NULL;
    for (unsigned i = 0; i < carts->count; i++)
        if (strcmp(carts->cart[i].id, id) == 0)
            return &carts->cart[i];
    return NULL;
}

const char *carts_file(const struct carts *carts, const char *id)
{
    const struct cart *cart = find(carts, id);
    return cart ? cart->file : NULL;
}

void carts_icon(const struct carts *carts, const char *id, char name[CART_ICON_NAME_BYTES])
{
    const struct cart *cart = find(carts, id);
    name[0] = 0;
    if (cart)
        icon_name(cart, name);
}
