// SPDX-License-Identifier: GPL-3.0-only
#include "song.h"
#include "codec.h"
#include "rv_libc.h"

enum { UNKNOWN = -1 };

struct file {
    rv_extension_handle owner;
    struct rv_file *file;
    uint32_t position;
    int failed;
};

/* tags_read asks for whole windows. A codec asks for a few bytes at a time,
 * mostly from the start: they come from the same window. */
struct shared {
    struct file f;
    uint32_t size, at, have;
    const char *path;
    unsigned char *window;
};

static int read_file(void *handle, uint32_t offset, void *out, uint32_t n)
{
    struct file *f = handle;
    uint32_t got = 0;
    if ((offset != f->position && rv_file_seek(f->owner, f->file, offset) != RV_OK) ||
        rv_file_read(f->owner, f->file, out, n, &got) != RV_OK || got != n) {
        f->failed = 1;
        return 1;
    }
    f->position = offset + n;
    return 0;
}

static int read_window(void *handle, uint32_t offset, void *out, uint32_t n)
{
    struct shared *s = handle;
    if (out == s->window && offset == s->at && n == s->have) {
        return 0; /* the codec left the window as tags_read wants it */
    }
    s->have = 0;
    if (read_file(&s->f, offset, out, n)) {
        return 1;
    }
    s->at = offset;
    s->have = out == s->window ? n : 0;
    return 0;
}

static uint32_t read_bytes(void *handle, uint64_t offset, void *out, uint32_t n)
{
    struct shared *s = handle;
    unsigned char *to = out;
    uint32_t done = 0;
    if (offset >= s->size) {
        return 0;
    }
    n = n < s->size - offset ? n : s->size - (uint32_t)offset;
    while (done < n) {
        uint32_t at = (uint32_t)offset + done;
        if (at < s->at || at - s->at >= s->have) {
            uint32_t from = at & ~511u, left = s->size - from;
            if (read_window(s, from, s->window, left < TAGS_WINDOW ? left : TAGS_WINDOW)) {
                return done;
            }
        }
        uint32_t skip = at - s->at, part = s->have - skip;
        part = part < n - done ? part : n - done;
        memcpy(to + done, s->window + skip, part);
        done += part;
    }
    return done;
}

static void on_field(void *song, const char *name, const char *value)
{
    tags_field(song, name, value);
}

static void on_block(void *song, enum codec_tag_block kind, uint64_t offset, uint32_t bytes)
{
    if (offset <= UINT32_MAX) {
        tags_block(song,
                   kind == CODEC_TAG_ID3        ? TAGS_ID3
                   : kind == CODEC_TAG_COMMENTS ? TAGS_COMMENTS
                                                : TAGS_PICTURE,
                   (uint32_t)offset, bytes);
    }
}

static struct codec_input codec_side(struct shared *s)
{
    return (struct codec_input){s, read_bytes, s->size};
}

static int own_tags(void *context, struct song *song)
{
    struct shared *s = context;
    struct codec_input input = codec_side(s);
    struct codec_tag_sink sink = {song, on_field, on_block};
    return RV_OPTIONAL(codec_read_tags, 0, s->path, &input, &sink);
}

static const char *ending(const char *path)
{
    const char *dot = NULL;
    for (; *path; path++) {
        dot = *path == '.' ? path + 1 : *path == '/' ? NULL : dot;
    }
    return dot ? dot : path;
}

static int is(const char *a, const char *b)
{
    for (; *a && (*a | 32) == *b; a++, b++) {
    }
    return !*a && !*b;
}

enum song_format song_format(const char *path)
{
    static const struct {
        char name[5];
        uint8_t format;
    } known[] = {{"mp3", SONG_MP3},   {"m4a", SONG_MP4},   {"m4b", SONG_MP4}, {"m4v", SONG_MP4},
                 {"mp4", SONG_MP4},   {"mov", SONG_MP4},   {"wav", SONG_WAV}, {"aif", SONG_AIFF},
                 {"aiff", SONG_AIFF}, {"aifc", SONG_AIFF}, {"afc", SONG_AIFF}};

    const char *end = ending(path);
    for (unsigned i = 0; i < sizeof known / sizeof *known; i++) {
        if (is(end, known[i].name)) {
            return (enum song_format)known[i].format;
        }
    }
    return RV_OPTIONAL(codec_probe, 0, path, NULL) ? SONG_CODEC : SONG_NONE;
}

uint32_t song_file_type(const char *path)
{
    const char *end = ending(path);
    enum song_format format = song_format(path);
    end = format == SONG_AIFF                ? "aiff"
          : is(end, "oga")                   ? "ogg"
          : is(end, "mp4") || is(end, "mov") ? "m4v"
                                             : end;
    uint32_t type = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t c = *end ? (unsigned char)*end++ : ' ';
        type |= (c >= 'a' && c <= 'z' ? c - 32 : c) << (24 - 8 * i);
    }
    return type;
}

enum tags_result song_read(rv_extension_handle owner, const char *path, struct tags_work *work,
                           struct tags *out, song_visit visit, void *context)
{
    enum song_format format = song_format(path);
    struct shared s = {.f = {.owner = owner}, .path = path, .window = work->window};
    memset(out, 0, sizeof *out);
    if (format == SONG_NONE) {
        out->why = "no extension plays this file type";
        return TAGS_REFUSED;
    }
    if (rv_file_open_path(owner, path, &s.f.file) != RV_OK) {
        return TAGS_IO;
    }
    enum tags_result result = TAGS_IO;
    if (rv_file_size(owner, s.f.file, &s.size) != RV_OK) {
        goto close;
    }
    /* The tags first: a codec looks further into the file for its audio, and
     * the window would have to come back to the start. */
    static const uint8_t formats[] = {[SONG_MP3] = TAGS_MP3,
                                      [SONG_MP4] = TAGS_MP4,
                                      [SONG_WAV] = TAGS_WAV,
                                      [SONG_AIFF] = TAGS_AIFF,
                                      [SONG_CODEC] = TAGS_OTHER};
    struct tags_own own = {&s, own_tags};
    result = tags_read((struct source){&s, s.size, read_window}, (enum tag_format)formats[format], &own, work,
                       out);
    if (format == SONG_MP3 || format == SONG_MP4 || result == TAGS_IO) {
        goto close;
    }
    struct codec_format sound = {0};
    struct codec_input input = codec_side(&s);
    int plays = RV_OPTIONAL(codec_inspect, UNKNOWN, path, &input, &sound);
    if (plays == UNKNOWN) { /* Codec before 0.2.10 opens the file itself */
        plays = RV_OPTIONAL(codec_probe, 0, path, &sound) ? CODEC_OPEN_STARTED : CODEC_OPEN_APPLE;
    }
    if (plays == CODEC_OPEN_RETRY || s.f.failed) {
        result = TAGS_IO;
    } else if (plays == CODEC_OPEN_STARTED) {
        result = TAGS_OK;
        out->why = NULL;
        out->rate = sound.rate;
        out->channels = sound.channels;
        out->bits = sound.bits;
        out->samples = sound.frames;
        uint64_t ms = sound.frames * 1000 / sound.rate;
        out->duration = ms > UINT32_MAX ? UINT32_MAX : (uint32_t)ms;
        out->bitrate = out->duration ? (uint32_t)((uint64_t)s.size * 8 / out->duration) : 0;
    } else if (plays == CODEC_OPEN_REFUSED || format == SONG_CODEC) {
        result = TAGS_REFUSED;
        out->why = "the format extension cannot play it";
    }
close:
    if (result == TAGS_OK && visit && out->cover) {
        struct source file = {&s.f, s.size, read_file};
        visit(context, &file, work, out);
    }
    rv_file_close(owner, s.f.file);
    return result;
}

int song_picture(rv_extension_handle owner, const char *path, struct tags_work *work, song_visit visit,
                 void *context)
{
    struct file f = {.owner = owner};
    struct source file = {&f, 0, read_file};
    if (rv_file_open_path(owner, path, &f.file) != RV_OK) {
        return 1;
    }
    int failed = rv_file_size(owner, f.file, &file.size) != RV_OK;
    if (!failed) {
        visit(context, &file, work, NULL);
    }
    rv_file_close(owner, f.file);
    return failed;
}
