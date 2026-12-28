/* SPDX-License-Identifier: GPL-3.0-only */

#include "zip.h"

#include "rv_libc.h"

/* Sizes and fields from the ZIP specification, APPNOTE.TXT 4.3.7, 4.3.12 and
 * 4.3.16. */
enum {
    LOCAL_BYTES = 30,
    LOCAL_FLAGS = 6,
    LOCAL_METHOD = 8,
    LOCAL_NAME_BYTES = 26,
    LOCAL_EXTRA_BYTES = 28,

    CENTRAL_BYTES = 46,
    CENTRAL_FLAGS = 8,
    CENTRAL_METHOD = 10,
    CENTRAL_STORED = 20,
    CENTRAL_SIZE = 24,
    CENTRAL_NAME_BYTES = 28,
    CENTRAL_EXTRA_BYTES = 30,
    CENTRAL_COMMENT_BYTES = 32,
    CENTRAL_AT = 42,

    END_BYTES = 22,
    END_DISKS = 4,
    END_DISK_COUNT = 8,
    END_COUNT = 10,
    END_DIRECTORY_BYTES = 12,
    END_DIRECTORY_AT = 16,
    END_COMMENT_BYTES = 20,

    FLAG_ENCRYPTED = 1,
};
#define LOCAL_MARK 0x04034b50u
#define CENTRAL_MARK 0x02014b50u
#define END_MARK 0x06054b50u

static uint32_t half(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8;
}

static uint32_t word(const uint8_t *p)
{
    return half(p) | half(p + 2) << 16;
}

static unsigned small_letter(char c)
{
    return (unsigned char)(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
}

uint32_t zip_hash(const char *name)
{
    uint32_t hash = 0x811c9dc5; /* FNV-1a */
    for (; *name; name++)
        hash = (hash ^ small_letter(*name)) * 0x01000193;
    return hash;
}

int zip_same_name(const char *a, const char *b)
{
    for (; small_letter(*a) == small_letter(*b); a++, b++)
        if (!*a)
            return 1;
    return 0;
}

int zip_find_directory(const struct zip_file *file, struct zip_directory *directory)
{
    uint8_t end[END_BYTES];
    if (file->bytes < END_BYTES || !file->read(file->ctx, file->bytes - END_BYTES, end, END_BYTES) ||
        word(end) != END_MARK || word(end + END_DISKS) || half(end + END_COMMENT_BYTES) ||
        half(end + END_COUNT) != half(end + END_DISK_COUNT))
        return 0;
    directory->count = half(end + END_COUNT);
    directory->at = word(end + END_DIRECTORY_AT);
    directory->bytes = word(end + END_DIRECTORY_BYTES);
    const uint32_t before_end = file->bytes - END_BYTES;
    return directory->count && directory->bytes <= ZIP_DIRECTORY_MOST &&
           directory->at <= before_end && directory->bytes == before_end - directory->at;
}

const struct zip_entry *zip_next(const struct zip_entry *entry)
{
    const uint32_t bytes = sizeof *entry + strlen(entry->name) + 1;
    return (const struct zip_entry *)((const char *)entry + ((bytes + 3) & ~3u));
}

/* 1 for a name that stays inside the package. */
static int is_safe(const char *name, uint32_t bytes)
{
    uint32_t part = 0;
    for (uint32_t i = 0; i <= bytes; i++) {
        if (i < bytes && name[i] != '/') {
            if ((unsigned char)name[i] < 32 || name[i] == '\\' || name[i] == ':')
                return 0;
            continue;
        }
        const uint32_t n = i - part;
        if (!n || (name[part] == '.' && (n == 1 || (n == 2 && name[part + 1] == '.'))))
            return 0;
        part = i + 1;
    }
    return 1;
}

/* 1 for a folder and for what macOS adds: "._name" and __MACOSX/. */
static int is_left_out(const char *name, uint32_t bytes)
{
    static const char mac[] = "__MACOSX/";
    if (!bytes || name[bytes - 1] == '/')
        return 1;
    if (bytes >= sizeof mac - 1 && memcmp(name, mac, sizeof mac - 1) == 0)
        return 1;
    uint32_t leaf = bytes;
    while (leaf && name[leaf - 1] != '/')
        leaf--;
    return bytes - leaf > 2 && name[leaf] == '.' && name[leaf + 1] == '_';
}

const char *zip_read_index(const struct zip_file *file, const struct zip_directory *directory,
                           void *space, struct zip_index *index)
{
    uint8_t *bytes = space;
    if (!file->read(file->ctx, directory->at, bytes, directory->bytes))
        return "its list of files is unreadable";
    *index = (struct zip_index){.limit = directory->at, .first = space};

    /* A record is shorter than the header it is made from, so the records
     * are written over the headers already read. */
    uint32_t from = 0, to = 0;
    for (uint32_t i = 0; i < directory->count; i++) {
        const uint8_t *header = bytes + from;
        if (directory->bytes - from < CENTRAL_BYTES || word(header) != CENTRAL_MARK)
            return "its list of files is damaged";
        const uint32_t name_bytes = half(header + CENTRAL_NAME_BYTES);
        const uint32_t next = CENTRAL_BYTES + name_bytes + half(header + CENTRAL_EXTRA_BYTES) +
                              half(header + CENTRAL_COMMENT_BYTES);
        if (next > directory->bytes - from)
            return "its list of files is damaged";
        const char *name = (const char *)header + CENTRAL_BYTES;
        from += next;
        if (is_left_out(name, name_bytes))
            continue;
        if (half(header + CENTRAL_FLAGS) & FLAG_ENCRYPTED)
            return "a file in it is encrypted";
        if (half(header + CENTRAL_METHOD) ||
            word(header + CENTRAL_STORED) != word(header + CENTRAL_SIZE))
            return "a file in it is compressed";
        const uint32_t size = word(header + CENTRAL_SIZE), at = word(header + CENTRAL_AT);
        if (at >= directory->at || size > directory->at - at ||
            directory->at - at - size < LOCAL_BYTES)
            return "a file in it is cut off";
        if (!is_safe(name, name_bytes))
            return "a file in it has a bad name";

        struct zip_entry *entry = (struct zip_entry *)(bytes + to);
        memmove(entry->name, name, name_bytes);
        entry->name[name_bytes] = 0;
        entry->hash = zip_hash(entry->name);
        entry->at = at;
        entry->bytes = size;
        if (zip_find_hash(index, entry->hash))
            return "two files in it have the same name";
        to = (uint32_t)((const uint8_t *)zip_next(entry) - bytes);
        index->count++;
    }
    if (from != directory->bytes)
        return "its list of files is damaged";
    return NULL;
}

const struct zip_entry *zip_find_hash(const struct zip_index *index, uint32_t hash)
{
    const struct zip_entry *entry = index->first;
    for (uint32_t i = 0; i < index->count; i++, entry = zip_next(entry))
        if (entry->hash == hash)
            return entry;
    return NULL;
}

const struct zip_entry *zip_find(const struct zip_index *index, const char *name)
{
    const struct zip_entry *entry = zip_find_hash(index, zip_hash(name));
    return entry && zip_same_name(entry->name, name) ? entry : NULL;
}

uint32_t zip_data(const struct zip_file *file, const struct zip_index *index,
                  const struct zip_entry *entry)
{
    uint8_t header[LOCAL_BYTES];
    if (!file->read(file->ctx, entry->at, header, sizeof header) || word(header) != LOCAL_MARK ||
        half(header + LOCAL_METHOD) || half(header + LOCAL_FLAGS) & FLAG_ENCRYPTED)
        return 0;
    const uint32_t start = entry->at + LOCAL_BYTES + half(header + LOCAL_NAME_BYTES) +
                           half(header + LOCAL_EXTRA_BYTES);
    return start <= index->limit && entry->bytes <= index->limit - start ? start : 0;
}
