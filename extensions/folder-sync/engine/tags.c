// SPDX-License-Identifier: GPL-3.0-only
#include "tags_private.h"

const unsigned char *song_peek(struct song *s, uint32_t at, uint32_t n)
{
    if (s->failed || at > s->in.size || n > s->in.size - at || n > TAGS_PEEK) {
        return NULL;
    }
    if (at < s->at || at - s->at > s->have || n > s->have - (at - s->at)) {
        uint32_t from = at & ~(uint32_t)(SECTOR - 1), left = s->in.size - from;
        uint32_t count = left < TAGS_WINDOW ? left : TAGS_WINDOW;
        s->have = 0;
        if (s->in.read(s->in.handle, from, s->window, count)) {
            s->failed = 1;
            return NULL;
        }
        s->at = from;
        s->have = count;
    }
    return s->window + (at - s->at);
}

struct stream stream_plain(struct song *s, uint32_t at, uint32_t end)
{
    return (struct stream){.song = s, .at = at, .end = end < s->in.size ? end : s->in.size};
}

/* The part of the packet that starts at a segment of its page. */
static int ogg_part(struct stream *s, uint32_t segment)
{
    const unsigned char *p = song_peek(s->song, s->page, 27);
    uint32_t count = p ? p[26] : 0;
    p = p ? song_peek(s->song, s->page, 27 + count) : NULL;
    s->more = 0;
    if (!p || memcmp(p, "OggS", 4) || segment > count) {
        s->at = s->end = 0;
        return 0;
    }
    uint32_t at = s->page + 27 + count, size = 0;
    for (uint32_t i = 0; i < segment; i++) {
        at += p[27 + i];
    }
    s->more = 1;
    while (s->more && segment < count) {
        size += p[27 + segment];
        s->more = p[27 + segment++] == 255;
    }
    s->segment = segment;
    s->at = at;
    s->end = at + size;
    return 1;
}

struct stream stream_ogg(struct song *s, uint32_t page, uint32_t segment)
{
    struct stream o = {.song = s, .kind = STREAM_OGG, .page = page};
    const unsigned char *p = song_peek(s, page, 27);
    if (p) {
        o.serial = le(p + 14, 4);
        ogg_part(&o, segment);
    }
    return o;
}

/* The next page of the stream that continues the packet. */
static int ogg_next(struct stream *s)
{
    uint32_t page = s->page;
    while (s->more) {
        const unsigned char *p = song_peek(s->song, page, 27);
        uint32_t count = p ? p[26] : 0, size = 27 + count;
        p = p ? song_peek(s->song, page, size) : NULL;
        if (!p || memcmp(p, "OggS", 4)) {
            break;
        }
        if (page != s->page && le(p + 14, 4) == s->serial) {
            s->page = page;
            if (!(p[5] & 1)) {
                break;
            }
            return ogg_part(s, 0);
        }
        for (uint32_t i = 0; i < count; i++) {
            size += p[27 + i];
        }
        page += size;
    }
    s->more = 0;
    return 0;
}

int stream_get(struct stream *s)
{
    for (;;) {
        while (s->at >= s->end) {
            if (!s->more || !ogg_next(s)) {
                s->ended = 1;
                return -1;
            }
        }
        const unsigned char *p = song_peek(s->song, s->at, 1);
        if (!p) {
            s->ended = 1;
            return -1;
        }
        s->at++;
        int skip = s->kind == STREAM_UNSYNCED && s->after_ff && !*p;
        s->after_ff = *p == 0xff;
        if (!skip) {
            return *p;
        }
    }
}

int stream_skip(struct stream *s, uint32_t n)
{
    if (s->kind == STREAM_UNSYNCED) {
        while (n && stream_get(s) >= 0) {
            n--;
        }
        return !n;
    }
    while (n) {
        uint32_t left = s->end - s->at, step = n < left ? n : left;
        s->at += step;
        n -= step;
        if (n && (!s->more || !ogg_next(s))) {
            return 0;
        }
    }
    return 1;
}

int stream_copy(struct stream *s, void *out, uint32_t n)
{
    unsigned char *p = out;
    while (n--) {
        int c = stream_get(s);
        if (c < 0) {
            return 0;
        }
        *p++ = (unsigned char)c;
    }
    return 1;
}

struct writer {
    char *out;
    uint32_t used, size;
    int full;
};

static void emit(struct writer *w, uint32_t cp)
{
    uint32_t n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (w->full || n >= w->size - w->used) {
        w->full = 1; /* never half a character, nor one after a gap */
        return;
    }
    if (n == 1) {
        w->out[w->used++] = (char)cp;
        return;
    }
    for (uint32_t i = n - 1; i; i--) {
        w->out[w->used + i] = (char)(0x80 | (cp & 63));
        cp >>= 6;
    }
    w->out[w->used] = (char)(cp | (n == 2 ? 0xc0 : n == 3 ? 0xe0 : 0xf0));
    w->used += n;
}

struct decoder {
    struct stream *from;
    uint32_t *left;
    enum encoding encoding;
    int little, held; /* held: a byte or unit that belongs to the next character, -1 for none */
};

static int next_byte(struct decoder *d)
{
    if (!*d->left) {
        return -1;
    }
    --*d->left;
    return stream_get(d->from);
}

static int next_unit(struct decoder *d)
{
    int a = next_byte(d), b = a < 0 ? -1 : next_byte(d);
    return b < 0 ? -1 : d->little ? a | b << 8 : a << 8 | b;
}

static int next_character(struct decoder *d)
{
    int c = d->held;
    d->held = -1;
    if (d->encoding == UTF16_BOM || d->encoding == UTF16_BE) {
        c = c < 0 ? next_unit(d) : c;
        if (c >= 0xd800 && c < 0xdc00) {
            int low = next_unit(d);
            if (low >= 0xdc00 && low < 0xe000) {
                return 0x10000 + ((c - 0xd800) << 10) + low - 0xdc00;
            }
            d->held = low;
            return 0xfffd;
        }
        return c >= 0xdc00 && c < 0xe000 ? 0xfffd : c;
    }
    c = c < 0 ? next_byte(d) : c;
    if (d->encoding == LATIN1 || c < 0x80) {
        return c;
    }
    int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc2 ? 1 : -1;
    int32_t cp = c & (0x3f >> (more < 0 ? 0 : more));
    if (more < 0 || c > 0xf4) {
        return 0xfffd;
    }
    for (int i = 0; i < more; i++) {
        int next = next_byte(d);
        if (next < 0x80 || next > 0xbf) {
            d->held = next;
            return 0xfffd;
        }
        cp = cp << 6 | (next & 0x3f);
    }
    int32_t least = more == 1 ? 0x80 : more == 2 ? 0x800 : 0x10000;
    return cp < least || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000) ? 0xfffd : cp;
}

void stream_text(struct stream *s, uint32_t *left, enum encoding encoding, int one, char *out, uint32_t size)
{
    struct decoder d = {.from = s, .left = left, .encoding = encoding, .held = -1};
    struct writer w = {.out = out, .size = size};
    int gap = 0;
    if (encoding == UTF16_BOM) {
        int first = next_unit(&d);
        d.little = first == 0xfffe;
        d.held = first == 0xfffe || first == 0xfeff ? -1 : first;
    }
    for (int c; (c = next_character(&d)) >= 0;) {
        if (!c && one) {
            break;
        }
        if (!c) {
            gap = w.used != 0;
            continue;
        }
        if (c == 0xfeff) {
            continue; /* each string of a list may have its mark */
        }
        if (gap) {
            emit(&w, ';');
            emit(&w, ' ');
            gap = 0;
        }
        emit(&w, c < 32 ? ' ' : (uint32_t)c);
    }
    uint32_t from = 0;
    while (w.used && out[w.used - 1] == ' ') {
        w.used--;
    }
    while (from < w.used && out[from] == ' ') {
        from++;
    }
    memmove(out, out + from, w.used - from);
    out[w.used - from] = 0;
}

int same_text(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned x = (unsigned char)*a, y = (unsigned char)*b;
        x += x >= 'A' && x <= 'Z' ? 32 : 0;
        y += y >= 'A' && y <= 'Z' ? 32 : 0;
        if (x != y || !x) {
            return x == y;
        }
    }
}

void take_text(struct song *s, enum tag_text kind, const char *text)
{
    char *out = s->out->text[kind];
    if (!out[0]) {
        uint32_t n = (uint32_t)strlen(text);
        memcpy(out, text, n < sizeof s->out->text[0] ? n + 1 : 0);
    }
}

static const char *digits(const char *p, uint32_t *value)
{
    uint32_t v = 0;
    while (*p == ' ') {
        p++;
    }
    for (; *p >= '0' && *p <= '9'; p++) {
        v = v < 100000 ? v * 10 + (uint32_t)(*p - '0') : v;
    }
    *value = v;
    return p;
}

void take_pair(const char *p, uint32_t *number, uint32_t *total)
{
    uint32_t a, b = 0;
    p = digits(p, &a);
    if (*p == '/') {
        digits(p + 1, &b);
    }
    *number = *number ? *number : a < 65536 ? a : 0;
    *total = *total ? *total : b < 65536 ? b : 0;
}

void take_year(struct song *s, const char *p)
{
    uint32_t year;
    digits(p, &year);
    if (!s->out->year && year < 10000) {
        s->out->year = year;
    }
}

/* 1000 * 10 ^ (-gain / 10), for a gain in hundredths of a dB. */
static uint32_t level(int32_t gain)
{
    /* 10 ^ (i / 10), 10 ^ (i / 100) and 10 ^ (i / 1000), times 2 ^ 30 */
    static const uint64_t steps[3][10] = {
        {1073741824, 1351760868, 1701766107, 2142396597, 2697117519, 3395469783, 4274643195, 5381456944,
         6774852899, 8529034476},
        {1073741824, 1098752484, 1124345717, 1150535093, 1177334498, 1204758142, 1232820564, 1261536644,
         1290921607, 1320991034},
        {1073741824, 1076217055, 1078697991, 1081184647, 1083677035, 1086175168, 1088679061, 1091188725,
         1093704175, 1096225423},
    };
    uint32_t up = (uint32_t)(10000 - gain), whole = up / 1000, rest = up % 1000;
    uint64_t v = steps[0][rest / 100] * steps[1][rest / 10 % 10] >> 30;
    v = (v * steps[2][rest % 10] >> 30) * 1000;
    for (; whole < 10; whole++) {
        v /= 10;
    }
    for (; whole > 10; whole--) {
        v *= 10; /* at most 10 ^ 3 for -30 dB */
    }
    v = (v + (1u << 29)) >> 30;
    return v > 65535 ? 65535 : v ? (uint32_t)v : 1;
}

/* Hundredths of a dB, rounded. 0 for a text that is not a gain. */
static int gain_text(const char *p, int32_t *out)
{
    int negative = *p == '-', any = 0;
    int32_t value = 0, unit = 1000;
    p += *p == '-' || *p == '+';
    for (; *p >= '0' && *p <= '9'; p++, any = 1) {
        value = value < 100000000 ? value * 10 + (*p - '0') * 1000 : value;
    }
    if (*p == '.' || *p == ',') {
        for (p++; *p >= '0' && *p <= '9'; p++, any = 1) {
            unit /= 10;
            value += (*p - '0') * unit;
        }
    }
    while (*p == ' ') {
        p++;
    }
    if (!any || (*p && !same_text(p, "dB"))) {
        return 0;
    }
    value = (value + 5) / 10;
    *out = negative ? -value : value;
    return *out >= -3000 && *out <= 6481;
}

static uint32_t norm_text(const char *p)
{
    uint32_t most = 0;
    for (int word = 0; word < 2; word++) {
        uint32_t v = 0, n = 0;
        while (*p == ' ') {
            p++;
        }
        for (; n < 9; p++, n++) {
            int c = *p | 32;
            int digit = *p >= '0' && *p <= '9' ? *p - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) {
                break;
            }
            v = v << 4 | (uint32_t)digit;
        }
        if (n != 8 || (*p && *p != ' ')) {
            return 0;
        }
        most = v > most ? v : most;
    }
    return most <= 1000000 ? most : 0;
}

void take_r128(struct song *s, const char *value)
{
    /* 1/256 dB towards -23 LUFS. ReplayGain aims 5 dB higher. */
    int negative = *value == '-', any = 0;
    int32_t v = 0;
    for (value += negative || *value == '+'; *value >= '0' && *value <= '9'; value++, any = 1) {
        v = v < 100000 ? v * 10 + (*value - '0') : v;
    }
    int32_t gain = ((negative ? -v : v) * 100 + (negative ? -128 : 128)) / 256 + 500;
    if (any && !*value && gain >= -3000 && gain <= 6481) {
        s->r128 = level(gain);
    }
}

int take_named(struct song *s, const char *name, const char *value)
{
    int32_t gain;
    if (same_text(name, "REPLAYGAIN_TRACK_GAIN")) {
        if (!s->gain && gain_text(value, &gain)) {
            s->gain = level(gain);
        }
    } else if (same_text(name, "iTunNORM")) {
        s->norm = s->norm ? s->norm : norm_text(value);
    } else {
        return 0;
    }
    return 1;
}

void take_cover(struct song *s, enum cover_form form, uint32_t type, uint32_t at, uint32_t size,
                uint32_t skip)
{
    struct tags *t = s->out;
    /* The front cover, or else the first picture that is not an icon. */
    if (!size || (t->cover && type != 3) || type == 1 || type == 2) {
        return;
    }
    t->cover = (uint8_t)form;
    t->cover_at = at;
    t->cover_size = size;
    t->cover_skip = skip;
    t->cover_print = 0;
    if (form != COVER_OGG) {
        /* The reader is here now. Later it would be a read of its own. */
        uint32_t n = size < COVER_SAMPLE ? size : COVER_SAMPLE, hash = 0x811c9dc5;
        const unsigned char *p = song_peek(s, at, n);
        while (p && n--) {
            hash = (hash ^ *p++) * 16777619;
        }
        t->cover_print = p ? hash | 1 : 0;
    }
}

enum tags_result refuse(struct song *s, enum tags_result result, const char *why)
{
    s->out->why = why;
    return result;
}

enum tags_result tags_read(struct source in, enum tag_format format, const struct tags_own *own,
                           struct tags_work *work, struct tags *out)
{
    static enum tags_result (*const readers[])(struct song *) = {[TAGS_MP3] = read_mp3,
                                                                 [TAGS_MP4] = read_mp4,
                                                                 [TAGS_WAV] = read_wav,
                                                                 [TAGS_AIFF] = read_aiff,
                                                                 [TAGS_OTHER] = read_other};
    struct song s = {.in = in, .window = work->window, .small = work->small, .out = out};
    memset(out, 0, sizeof *out);
    int known = format == TAGS_OTHER && own ? own->read(own->context, &s) : 0;
    s.have = 0;
    enum tags_result result = known < 0 ? TAGS_IO : known ? TAGS_OK : readers[format](&s);
    out->sound_check = s.r128 ? s.r128 : s.gain ? s.gain : s.norm;
    return s.failed ? TAGS_IO : result;
}
