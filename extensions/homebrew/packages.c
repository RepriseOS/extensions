/* SPDX-License-Identifier: GPL-3.0-only */

#include "packages.h"

#include "rv_libc.h"
#include "zip.h"

#define PACKAGES_MOST 256
#define NAME_BYTES 128
#define PATH_BYTES 258 /* the text of Apple's legacy path */
#define NAME_OF "content:" /* in front of a content folder for rv_file_open */
#define MANIFEST_MOST (128 * 1024)
#define CONTENT_ROOT "/Reprise/"

/* An alias is ALIAS_START, the content folder's first letter, the hash of the
 * package's file name, "/", the hash of the name in the package and its
 * extension. The name fits MediaRecordPath_MaxChars. */
#define ALIAS_START "/.eapp/"
#define HASH_DIGITS 8
#define EXTENSION_MOST 5
_Static_assert(PACKAGE_ALIAS_BYTES <= MediaRecordPath_MaxChars, "the player keeps the alias");
_Static_assert(sizeof ALIAS_START + 1 + HASH_DIGITS + 1 + HASH_DIGITS + EXTENSION_MOST <=
                   PACKAGE_ALIAS_BYTES,
               "the alias fits");

static rv_extension_handle self;

struct package {
    char id[PACKAGE_ID_BYTES];
    uint32_t icon, icon_bytes; /* where its icon file starts; 0 without one */
    const char *file;
};

struct packages {
    const char *content;
    unsigned count;
    struct package package[];
};

struct opened {
    struct rv_file *file;
    struct zip_file zip;
    struct zip_index index;
    void *space;
};

/* The package that started last. The file worker reads it, and it changes only
 * while no eApp runs. */
static struct {
    char id[PACKAGE_ID_BYTES];
    char content[8];
    char file[NAME_BYTES];
    char path[PATH_BYTES];
    char program[NAME_BYTES];
    uint32_t hash; /* of the file name */
    struct zip_index index;
    void *space;
} started;

/* The package Apple is asked about while a folder is scanned. */
static struct {
    const char *id, *manifest;
    uint32_t bytes;
} scanned;

void packages_init(rv_extension_handle handle)
{
    self = handle;
}

void content_list(rv_extension_handle handle, const char *content,
                  int (*each)(const char *entry, int is_folder, void *arg), void *arg)
{
    char name[sizeof NAME_OF + sizeof started.content];
    rv_format(name, sizeof name, NAME_OF "%s", content);
    rv_file_list(handle, name, each, arg);
}

static int read_file(void *ctx, uint32_t at, void *out, uint32_t bytes)
{
    struct opened *opened = ctx;
    uint32_t got = 0;
    return rv_file_seek(self, opened->file, at) == RV_OK &&
           rv_file_read(self, opened->file, out, bytes, &got) == RV_OK && got == bytes;
}

static void close_package(struct opened *opened)
{
    rv_file_close(self, opened->file);
    if (opened->space)
        rv_free(self, opened->space);
}

static int open_package(struct opened *opened, const char *content, const char *file)
{
    struct zip_directory directory;
    const char *problem = "it is no ZIP file, or one with a comment or a list of files over 256 KB";
    memset(opened, 0, sizeof *opened);
    const uint32_t capacity = sizeof NAME_OF + PATH_BYTES;
    char *path = rv_alloc(self, capacity); /* the player's task has a small stack */
    if (!path)
        return 0;
    rv_format(path, capacity, NAME_OF "%s/%s", content, file);
    const int found = rv_file_open(self, path, RV_FILE_READ, &opened->file) == RV_OK;
    rv_free(self, path);
    if (!found)
        return 0;
    opened->zip.read = read_file;
    opened->zip.ctx = opened;
    if (rv_file_size(self, opened->file, &opened->zip.bytes) == RV_OK &&
        zip_find_directory(&opened->zip, &directory)) {
        opened->space = rv_alloc(self, directory.bytes);
        problem = opened->space ? zip_read_index(&opened->zip, &directory, opened->space,
                                                 &opened->index)
                                : "no memory for its list of files";
        if (!problem)
            return 1;
    }
    rv_log_warn(self, "%s left out: %s", file, problem);
    close_package(opened);
    return 0;
}

static uint32_t place_of(struct opened *opened, const char *name, uint32_t *bytes)
{
    const struct zip_entry *entry = zip_find(&opened->index, name);
    if (!entry)
        return 0;
    *bytes = entry->bytes;
    return zip_data(&opened->zip, &opened->index, entry);
}

/* The manifest with a NUL after it, from rv_alloc. */
static char *read_manifest(struct opened *opened, uint32_t *bytes)
{
    const uint32_t at = place_of(opened, "Manifest.plist", bytes);
    if (!at || *bytes > MANIFEST_MOST)
        return NULL;
    char *text = rv_alloc(self, *bytes + 1);
    if (!text)
        return NULL;
    if (!read_file(opened, at, text, *bytes)) {
        rv_free(self, text);
        return NULL;
    }
    text[*bytes] = 0;
    return text;
}

static int starts_with(const char *text, const char *start)
{
    while (*start)
        if (*text++ != *start++)
            return 0;
    return 1;
}

/* The string for `key` in the property list `text`. 0 when it is missing, empty
 * or longer than `out`. */
static int manifest_string(const char *text, const char *key, char *out, unsigned capacity)
{
    for (; *text; text++) {
        if (!starts_with(text, "<key>") || !starts_with(text + 5, key) ||
            !starts_with(text + 5 + strlen(key), "</key>"))
            continue;
        text += 5 + strlen(key) + 6;
        while (*text == ' ' || *text == '\t' || *text == '\r' || *text == '\n')
            text++;
        if (!starts_with(text, "<string>"))
            return 0;
        text += 8;
        unsigned n = 0;
        while (text[n] && text[n] != '<')
            n++;
        if (!n || n >= capacity)
            return 0;
        memcpy(out, text, n);
        out[n] = 0;
        return 1;
    }
    return 0;
}

static int is_id(const char *id)
{
    if (*id == '.')
        return 0;
    for (; *id; id++)
        if (*id == '/' || *id == '\\' || *id == ':' || *id == '&')
            return 0;
    return 1;
}

static int is_package_name(const char *name)
{
    const unsigned n = strlen(name);
    return name[0] != '.' && n > 5 && n < NAME_BYTES && zip_same_name(name + n - 5, ".eapp");
}

/* Scanning */

struct names {
    unsigned count, bytes;
    struct packages *packages;
    char *text;
};

static int count_name(const char *name, int is_folder, void *arg)
{
    struct names *names = arg;
    const unsigned n = strlen(name);
    if (is_folder)
        return 1;
    if (n >= NAME_BYTES && zip_same_name(name + n - 5, ".eapp"))
        rv_log_warn(self, "%s left out: its name is too long", name);
    if (!is_package_name(name))
        return 1;
    if (names->count == PACKAGES_MOST) {
        rv_log_warn(self, "%s left out: more than %u packages", name, PACKAGES_MOST);
        return 1;
    }
    names->count++;
    names->bytes += strlen(name) + 1;
    return 1;
}

static int copy_name(const char *name, int is_folder, void *arg)
{
    struct names *names = arg;
    const unsigned n = strlen(name) + 1;
    if (is_folder || !is_package_name(name) || names->packages->count == names->count ||
        n > names->bytes)
        return 1;
    memcpy(names->text, name, n);
    names->packages->package[names->packages->count++].file = names->text;
    names->text += n;
    names->bytes -= n;
    return 1;
}

static int small(char c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : (unsigned char)c;
}

static int compare_names(const char *a, const char *b)
{
    while (*a && small(*a) == small(*b))
        a++, b++;
    return small(*a) - small(*b);
}

static void sort(struct packages *packages)
{
    for (unsigned i = 1; i < packages->count; i++) {
        const char *file = packages->package[i].file;
        unsigned at = i;
        for (; at && compare_names(packages->package[at - 1].file, file) > 0; at--)
            packages->package[at].file = packages->package[at - 1].file;
        packages->package[at].file = file;
    }
}

int package_is_scanned(const char *id)
{
    return scanned.id && strcmp(scanned.id, id) == 0;
}

/* Adds the entry Apple's scan makes for a folder. Apple reads the manifest
 * through on_read_manifest in main.c. The entry's icon path is the package. */
static int add_entry(void *list, struct opened *opened, struct package *package,
                     const char *path)
{
    uint32_t words[6][NativeString_bytes / sizeof(uint32_t)];
    uint32_t localized[GameLocalizedNames_bytes / sizeof(uint32_t)];
    struct NativeString *id = (struct NativeString *)words[0];
    struct NativeString *name = (struct NativeString *)words[1];
    struct NativeString *version = (struct NativeString *)words[2];
    struct NativeString *data = (struct NativeString *)words[3];
    struct NativePath *artwork = (struct NativePath *)words[4];
    struct NativePath *empty = (struct NativePath *)words[5];
    int added = 0;

    NativeString_InitUtf8(id, package->id);
    NativeString_InitEmpty(name);
    NativeString_InitEmpty(version);
    NativeString_InitEmpty(data);
    NativePath_InitEmpty(artwork);
    NativePath_InitEmpty(empty);
    GameLocalizedNames_Construct(localized);
    if (GameCatalog_ReadManifestMetadata(id, GameStorage_Disk, name, version, data, artwork,
                                         localized)) {
        char icon[NAME_BYTES];
        if (manifest_string(scanned.manifest, "LaunchingArtwork", icon, sizeof icon))
            package->icon = place_of(opened, icon, &package->icon_bytes);
        NativePath_Destroy(artwork);
        NativePath_InitUtf8(artwork, path);
        void *entry = Runtime_OperatorNew(GameListEntry_bytes);
        if (entry) {
            entry = GameListEntry_Construct(entry, name, empty, id, artwork, version, data,
                                            localized, GameStorage_Disk);
            GameList_Add(list, &entry);
            added = 1;
        }
    } else {
        rv_log_warn(self, "%s: Apple refused its manifest", path);
    }
    GameLocalizedNames_Destroy(localized);
    NativePath_Destroy(empty);
    NativePath_Destroy(artwork);
    NativeString_Destroy(data);
    NativeString_Destroy(version);
    NativeString_Destroy(name);
    NativeString_Destroy(id);
    return added;
}

static int has_folder(const char *content, const char *id)
{
    char path[sizeof NAME_OF + PATH_BYTES];
    struct rv_file *file;
    rv_format(path, sizeof path, NAME_OF "%s/%s/Manifest.plist", content, id);
    if (rv_file_open(self, path, RV_FILE_READ, &file) != RV_OK)
        return 0;
    rv_file_close(self, file);
    return 1;
}

static const struct package *find_package(const struct packages *packages, unsigned count,
                                          const char *id)
{
    for (unsigned i = 0; i < count; i++)
        if (strcmp(packages->package[i].id, id) == 0)
            return &packages->package[i];
    return NULL;
}

static int read_package(const struct packages *packages, unsigned kept, struct package *package,
                        void *list)
{
    struct opened opened;
    char path[PATH_BYTES];
    uint32_t bytes;
    int kept_too = 0;
    if (!open_package(&opened, packages->content, package->file))
        return 0;
    char *manifest = read_manifest(&opened, &bytes);
    if (!manifest || !manifest_string(manifest, "GUID", package->id, sizeof package->id) ||
        !is_id(package->id)) {
        rv_log_warn(self, "%s left out: its manifest has no id, or one that cannot be used", package->file);
    } else if (find_package(packages, kept, package->id) ||
               has_folder(packages->content, package->id)) {
        rv_log_warn(self, "%s left out: a second %s", package->file, package->id);
    } else {
        kept_too = 1;
        if (list) {
            scanned.id = package->id;
            scanned.manifest = manifest;
            scanned.bytes = bytes;
            rv_format(path, sizeof path, CONTENT_ROOT "%s/%s", packages->content,
                      package->file);
            kept_too = add_entry(list, &opened, package, path);
            scanned.id = NULL;
        }
    }
    if (manifest)
        rv_free(self, manifest);
    close_package(&opened);
    return kept_too;
}

struct packages *packages_scan(void *list, const char *content)
{
    struct names names = {0};
    content_list(self, content, count_name, &names);
    if (!names.count)
        return NULL;
    const uint32_t bytes =
        sizeof(struct packages) + names.count * sizeof(struct package) + names.bytes;
    struct packages *packages = rv_alloc(self, bytes);
    if (!packages)
        return NULL;
    memset(packages, 0, bytes);
    packages->content = content;
    names.packages = packages;
    names.text = (char *)&packages->package[names.count];
    content_list(self, content, copy_name, &names);
    sort(packages);

    unsigned kept = 0;
    for (unsigned i = 0; i < packages->count; i++) {
        struct package package = {.file = packages->package[i].file};
        if (read_package(packages, kept, &package, list))
            packages->package[kept++] = package;
    }
    packages->count = kept;
    return packages;
}

unsigned packages_count(const struct packages *packages)
{
    return packages ? packages->count : 0;
}

int packages_has(const struct packages *packages, const char *id)
{
    return id && find_package(packages, packages_count(packages), id) != NULL;
}

int packages_own_folder(const struct packages *packages, const char *name)
{
    for (unsigned i = 0; i < packages_count(packages); i++)
        if (zip_same_name(packages->package[i].id, name))
            return 1;
    return 0;
}

int packages_have_started(const struct packages *packages)
{
    return started.space && packages_has(packages, started.id);
}

int packages_icon(const struct packages *packages, const char *path, uint32_t *offset,
                  uint32_t bytes)
{
    const unsigned n = strlen(path);
    if (n < 5 || !zip_same_name(path + n - 5, ".eapp"))
        return 1;
    for (unsigned i = 0; i < packages_count(packages); i++) {
        const char *file = packages->package[i].file;
        const unsigned k = strlen(file);
        if (n <= k || path[n - k - 1] != '/' || strcmp(path + n - k, file) != 0)
            continue;
        const struct package *package = &packages->package[i];
        if (!package->icon || *offset > package->icon_bytes ||
            bytes > package->icon_bytes - *offset)
            return 0;
        *offset += package->icon;
        return 1;
    }
    return 0;
}

/* Starting */

void packages_unload(void)
{
    if (started.space)
        rv_free(self, started.space);
    memset(&started, 0, sizeof started);
}

static int parse_manifest(const char *text, uint32_t bytes, void *out_manifest)
{
    uint32_t parser[GameManifestParser_bytes / sizeof(uint32_t)];
    GameManifestParser_Init(parser, text, bytes);
    const int read = GameManifestParser_Parse(parser, out_manifest);
    GameManifestParser_Destroy(parser);
    return read;
}

int packages_read_manifest(const struct packages *packages, const char *id, void *out_manifest)
{
    struct opened opened;
    uint32_t bytes;
    int read = 0;
    if (package_is_scanned(id))
        return parse_manifest(scanned.manifest, scanned.bytes, out_manifest);

    const struct package *package = find_package(packages, packages_count(packages), id);
    packages_unload();
    if (!package || !open_package(&opened, packages->content, package->file))
        return 0;
    char *manifest = read_manifest(&opened, &bytes);
    if (manifest) {
        read = manifest_string(manifest, "ExecutablePath", started.program,
                               sizeof started.program) &&
               parse_manifest(manifest, bytes, out_manifest);
        rv_free(self, manifest);
    }
    if (read) {
        rv_format(started.id, sizeof started.id, "%s", package->id);
        rv_format(started.content, sizeof started.content, "%s", packages->content);
        rv_format(started.file, sizeof started.file, "%s", package->file);
        rv_format(started.path, sizeof started.path, CONTENT_ROOT "%s/%s", packages->content,
                  package->file);
        started.hash = zip_hash(package->file);
        started.index = opened.index;
        started.space = opened.space;
        opened.space = NULL;
    }
    close_package(&opened);
    return read;
}

int packages_read_program(const char *id, void *buffer, uint32_t capacity, uint32_t *out_bytes)
{
    struct opened opened;
    uint32_t bytes = 0;
    *out_bytes = 0;
    if (!started.space || strcmp(started.id, id) != 0 ||
        !open_package(&opened, started.content, started.file))
        return 0;
    const uint32_t at = place_of(&opened, started.program, &bytes);
    if (at && bytes <= capacity && read_file(&opened, at, buffer, bytes))
        *out_bytes = bytes;
    close_package(&opened);
    return *out_bytes != 0;
}

/* Aliases */

int package_alias(const char *id, const char *leaf, char path[PACKAGE_ALIAS_BYTES])
{
    /* Homebrew knows a manifest by its plain path. */
    if (!started.space || strcmp(started.id, id) != 0 || strcmp(leaf, "Manifest.plist") == 0)
        return 0;
    const struct zip_entry *entry = zip_find(&started.index, leaf);
    if (!entry)
        return 0;
    const char *extension = "";
    for (const char *at = entry->name; *at; at++) {
        if (*at == '/')
            extension = "";
        else if (*at == '.')
            extension = at;
    }
    if (strlen(extension) > EXTENSION_MOST)
        extension = "";
    rv_format(path, PACKAGE_ALIAS_BYTES, ALIAS_START "%c%08lx/%08lx%s", started.content[0],
              (unsigned long)started.hash, (unsigned long)entry->hash, extension);
    return 1;
}

struct alias {
    char content; /* the content folder's first letter */
    uint32_t package, name;
};

static int is_separator(char c)
{
    return c == '/' || c == '\\' || c == ':';
}

static const char *read_hash(const char *at, uint32_t *hash)
{
    *hash = 0;
    for (int i = 0; i < HASH_DIGITS; i++, at++) {
        const int c = small(*at);
        if (c >= '0' && c <= '9')
            *hash = *hash << 4 | (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f')
            *hash = *hash << 4 | (uint32_t)(c - 'a' + 10);
        else
            return NULL;
    }
    return at;
}

/* The player writes the separators of a path its own way. */
static int read_alias(const char *path, struct alias *alias)
{
    if (is_separator(*path))
        path++;
    for (const char *start = ".eapp"; *start; start++, path++)
        if (small(*path) != *start)
            return 0;
    if (!is_separator(*path))
        return 0;
    alias->content = path[1];
    if (!alias->content)
        return 0;
    path = read_hash(path + 2, &alias->package);
    return path && is_separator(*path) && read_hash(path + 1, &alias->name) != NULL;
}

/* A file of a package: the package's path and the file's part of it. */
struct place {
    char path[PATH_BYTES];
    uint32_t at, bytes;
};

struct wanted {
    uint32_t hash;
    char file[NAME_BYTES];
};

static int find_file(const char *name, int is_folder, void *arg)
{
    struct wanted *wanted = arg;
    if (!is_folder && is_package_name(name) && zip_hash(name) == wanted->hash)
        memcpy(wanted->file, name, strlen(name) + 1);
    return !wanted->file[0];
}

/* Reads the disk alone, so any task may call it. */
static int find_on_disk(const struct alias *alias, struct place *place)
{
    const char *content = small(alias->content) == 'g' ? "Games" : "Apps";
    struct wanted wanted = {.hash = alias->package};
    struct opened opened;
    content_list(self, content, find_file, &wanted);
    if (!wanted.file[0] || !open_package(&opened, content, wanted.file))
        return 0;
    const struct zip_entry *entry = zip_find_hash(&opened.index, alias->name);
    place->at = entry ? zip_data(&opened.zip, &opened.index, entry) : 0;
    place->bytes = entry ? entry->bytes : 0;
    close_package(&opened);
    rv_format(place->path, sizeof place->path, CONTENT_ROOT "%s/%s", content, wanted.file);
    return place->at != 0;
}

static const struct zip_entry *find_started(const struct alias *alias)
{
    if (!started.space || alias->content != started.content[0] ||
        alias->package != started.hash)
        return NULL;
    return zip_find_hash(&started.index, alias->name);
}

/* The file layer. An open handle on a part of a package keeps the part's start
 * in FileHandle_buffer. Its size field is the part's end, where Apple's reads
 * stop. */

static uint32_t part_of(void *handle)
{
    return handle ? RV_FIELD(handle, FileHandle_buffer, uint32_t) : 0;
}

static int is_open(void *handle)
{
    return handle && RV_FIELD(handle, FileHandle_descriptor, int32_t) != -1;
}

static void show_part(void *handle, uint32_t at, uint32_t bytes)
{
    if (File_SeekLegacyHandle64(handle, at, 0) != FileStatus_Ok)
        at = bytes = 0;
    RV_FIELD(handle, FileHandle_size, uint32_t) = at + bytes;
    RV_FIELD(handle, FileHandle_buffer, uint32_t) = at;
}

static int read_handle(void *handle, uint32_t at, void *out, uint32_t bytes)
{
    uint32_t got = 0;
    return File_SeekLegacyHandle64(handle, at, 0) == FileStatus_Ok &&
           FileHandle_ReadDefault(handle, bytes, out, &got) == FileStatus_Ok && got == bytes;
}

uint32_t on_game_file_open(void *handle, const char *path, int read_only, int volume,
                           const void *next, uint32_t buffer_bytes, int flag)
{
    struct alias alias;
    const struct zip_entry *entry = read_alias(path, &alias) ? find_started(&alias) : NULL;
    if (entry)
        path = started.path;
    void *file = (void *)rv_hook_next(next, (uint32_t)handle, (uint32_t)path,
                                      (uint32_t)read_only, (uint32_t)volume, buffer_bytes,
                                      (uint32_t)flag);
    if (entry && is_open(file)) {
        const struct zip_file zip = {
            read_handle, file, RV_FIELD(file, FileHandle_size, uint32_t)};
        const uint32_t at = zip_data(&zip, &started.index, entry);
        show_part(file, at, at ? entry->bytes : 0);
    }
    return (uint32_t)file;
}

uint32_t on_media_file_open(void *handle, const char *path, int read_only, int volume,
                            const void *next, uint32_t buffer_bytes, int flag)
{
    struct alias alias;
    struct place *place = read_alias(path, &alias) ? rv_alloc(self, sizeof *place) : NULL;
    const int found = place && find_on_disk(&alias, place);
    void *file = (void *)rv_hook_next(next, (uint32_t)handle,
                                      (uint32_t)(found ? place->path : path),
                                      (uint32_t)read_only, (uint32_t)volume, buffer_bytes,
                                      (uint32_t)flag);
    if (found && is_open(file))
        show_part(file, place->at, place->bytes);
    if (place)
        rv_free(self, place);
    return (uint32_t)file;
}

uint32_t on_file_seek(void *handle, uint32_t unused, uint32_t low, uint32_t high,
                      const void *next, uint32_t whence)
{
    const uint32_t part = part_of(handle);
    if (!part)
        return rv_hook_next(next, (uint32_t)handle, unused, low, high, whence, 0);
    const int64_t bytes = RV_FIELD(handle, FileHandle_size, uint32_t) - part;
    int64_t to = (int64_t)((uint64_t)high << 32 | low);
    if (whence == 1)
        to += RV_FIELD(handle, FileHandle_position, uint32_t) - part;
    else if (whence == 2)
        to += bytes;
    if (to < 0 || to > bytes)
        return FileStatus_EndOfFile;
    return rv_hook_next(next, (uint32_t)handle, unused, part + (uint32_t)to, 0, 0, 0);
}

/* The app polls the stored size from its own task, so one store sets it. */
uint32_t on_file_size(void *handle, uint32_t *out, const void *next)
{
    const uint32_t part = part_of(handle);
    if (!part)
        return rv_hook_next(next, (uint32_t)handle, (uint32_t)out, 0, 0, 0, 0);
    *out = RV_FIELD(handle, FileHandle_size, uint32_t) - part;
    return FileStatus_Ok;
}

uint32_t on_file_position(void *handle, uint32_t *out, const void *next)
{
    const uint32_t part = part_of(handle);
    if (!part)
        return rv_hook_next(next, (uint32_t)handle, (uint32_t)out, 0, 0, 0, 0);
    *out = RV_FIELD(handle, FileHandle_position, uint32_t) - part;
    return FileStatus_Ok;
}

/* The player asks for a file's state before it queues the file. */
uint32_t on_file_stat(void *path, void *stat, uint16_t *out, const void *next)
{
    struct alias alias;
    if (!read_alias((const char *)path + LegacyPath_text, &alias))
        return rv_hook_next(next, (uint32_t)path, (uint32_t)stat, (uint32_t)out, 0, 0, 0);
    uint32_t status = FileError_NotFound;
    struct place *place = rv_alloc(self, sizeof *place + LegacyPath_text + PATH_BYTES);
    if (place && find_on_disk(&alias, place)) {
        char *legacy = (char *)(place + 1);
        memcpy(legacy, path, LegacyPath_text);
        memcpy(legacy + LegacyPath_text, place->path, PATH_BYTES);
        status = rv_hook_next(next, (uint32_t)legacy, (uint32_t)stat, (uint32_t)out, 0, 0, 0);
        if (!status)
            RV_FIELD(stat, FileStat_size, uint32_t) = place->bytes;
    }
    if (place)
        rv_free(self, place);
    return status;
}

/* Folder listings */

static void add_name(void *list, const char *name, int is_folder)
{
    uint8_t **link = &RV_FIELD(list, GameDirectoryList_first, uint8_t *);
    for (; *link; link = &RV_FIELD(*link, GameDirectoryEntry_next, uint8_t *))
        if (zip_same_name(NativeString_GetUtf8((struct NativeString *)*link), name))
            return;
    uint8_t *node = Runtime_OperatorNew(GameDirectoryEntry_bytes);
    if (!node)
        return;
    memset(node, 0, GameDirectoryEntry_bytes);
    NativeString_InitUtf8((struct NativeString *)node, name);
    node[GameDirectoryEntry_is_directory] = (uint8_t)is_folder;
    *link = node;
}

/* Adds what the started package has in the folder Apple listed. The folder on
 * the disk holds what the user added and may be missing. */
uint32_t on_folder_list(void *list, void *queued, const void *next)
{
    char folder[PATH_BYTES], name[NAME_BYTES];
    int found = 0;
    const uint32_t result = rv_hook_next(next, (uint32_t)list, (uint32_t)queued, 0, 0, 0, 0);
    if (!started.space)
        return result;
    rv_format(folder, sizeof folder, CONTENT_ROOT "%s/%s/", started.content, started.id);
    const char *path = NativeString_GetUtf8(
        (struct NativeString *)((uint8_t *)queued + GameFileQueueEntry_path));
    if (!starts_with(path, folder))
        return result;
    rv_format(folder, sizeof folder, "%s", path + strlen(folder));
    unsigned k = strlen(folder);
    while (k && folder[k - 1] == '/')
        folder[--k] = 0;

    const struct zip_entry *entry = started.index.first;
    for (uint32_t i = 0; i < started.index.count; i++, entry = zip_next(entry)) {
        const char *rest = entry->name;
        if (k) {
            if (strlen(rest) <= k || rest[k] != '/' || k >= sizeof name)
                continue;
            memcpy(name, rest, k);
            name[k] = 0;
            if (!zip_same_name(name, folder))
                continue;
            rest += k + 1;
        }
        unsigned n = 0;
        while (rest[n] && rest[n] != '/')
            n++;
        if (!n || n >= sizeof name)
            continue;
        memcpy(name, rest, n);
        name[n] = 0;
        add_name(list, name, rest[n] == '/');
        found = 1;
    }
    if (!found)
        return result;

    uint8_t *first = RV_FIELD(list, GameDirectoryList_first, uint8_t *);
    uint32_t count = 0;
    for (uint8_t *node = first; node; node = RV_FIELD(node, GameDirectoryEntry_next, uint8_t *))
        count++;
    RV_FIELD(list, GameDirectoryList_cursor, uint8_t *) = first;
    RV_FIELD(list, GameDirectoryList_status, uint32_t) = FileStatus_Ok;
    uint8_t *request = RV_FIELD(queued, GameFileQueueEntry_request, uint8_t *);
    uint8_t *completion = RV_FIELD(request, GameFileRequest_completion, uint8_t *);
    RV_FIELD(request, GameFileRequest_size, uint32_t) = count;
    if (completion)
        RV_FIELD(completion, GameFileCompletion_size, uint32_t) = count;
    RV_FIELD(request, GameFileRequest_result, uint32_t) = FileStatus_Ok;
    return result;
}
