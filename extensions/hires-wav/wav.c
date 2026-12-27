/* SPDX-License-Identifier: GPL-3.0-only */

/* WAV (RIFF WAVE with PCM, IEEE float or WAVE_FORMAT_EXTENSIBLE) and AIFF or
 * AIFF-C (NONE, sowt, fl32, fl64) readers. Samples come out as int32: 8 and
 * 16-bit at 16 bits, 24-bit at 24, and 32-bit integers and floats at 30.
 * Floats convert by their bits, which keeps soft-float out of the loop.
 *
 * Based on morgenman/repriseos-with-more-codecs payload/codecs/wav_source.c
 * (fca3a74) by morgenman. */

#include "rv_libc.h"
#include "wav.h"

enum {
    CHUNK_LIMIT = 64, /* chunks looked at before the data */
    WAVE_EXTENSIBLE = 0xfffe,
    FULL_SCALE = 1 << 29, /* a float of 1.0 */
};

static uint32_t le(const uint8_t *at, int bytes)
{
    uint32_t value = 0;
    while (bytes--)
        value = value << 8 | at[bytes];
    return value;
}

static uint32_t be(const uint8_t *at, int bytes)
{
    uint32_t value = 0;
    for (int i = 0; i < bytes; i++)
        value = value << 8 | at[i];
    return value;
}

static int read_exact(struct wav *wav, uint64_t offset, void *buffer, uint32_t bytes)
{
    return wav->read(wav->context, offset, buffer, bytes) == bytes;
}

/* An 80-bit IEEE extended value, the AIFF sample rate, as an integer. */
static uint32_t extended(const uint8_t *at)
{
    int exponent = (int)(be(at, 2) & 0x7fff) - 16383 - 31;
    uint32_t mantissa = be(at + 2, 4);
    if (exponent > 0 || exponent < -31)
        return 0;
    return mantissa >> -exponent;
}

static int parse_riff(struct wav *wav)
{
    uint8_t head[40];
    uint64_t at = 12;
    int have_format = 0;
    for (int i = 0; i < CHUNK_LIMIT && read_exact(wav, at, head, 8); i++) {
        uint32_t bytes = le(head + 4, 4);
        if (!memcmp(head, "fmt ", 4)) {
            if (bytes < 16 || !read_exact(wav, at + 8, head, bytes < 40 ? bytes : 40))
                return -1;
            wav->format = (uint16_t)le(head, 2);
            wav->channels = (uint16_t)le(head + 2, 2);
            wav->rate = le(head + 4, 4);
            wav->bits = (uint16_t)le(head + 14, 2);
            wav->width = (uint16_t)((wav->bits + 7) / 8);
            /* The container may be wider than the bits, as 20 bits in 4 bytes. */
            uint16_t align = (uint16_t)le(head + 12, 2);
            if (wav->channels && align % wav->channels == 0 &&
                align / wav->channels > wav->width)
                wav->width = (uint16_t)(align / wav->channels);
            wav->extensible = wav->format == WAVE_EXTENSIBLE;
            if (wav->extensible && bytes >= 40) {
                uint16_t valid = (uint16_t)le(head + 18, 2);
                wav->format = (uint16_t)le(head + 24, 2); /* the sub-format GUID's first word */
                if (valid && valid <= wav->bits)
                    wav->bits = valid;
            }
            have_format = 1;
        } else if (!memcmp(head, "data", 4) && have_format) {
            wav->data = at + 8;
            if (wav->data >= wav->size)
                return -1;
            uint64_t left = wav->size - wav->data;
            /* 0 and 0xffffffff mark an unknown length. */
            if (bytes && bytes != UINT32_MAX && bytes < left)
                left = bytes;
            uint32_t frame = (uint32_t)wav->width * wav->channels;
            wav->frames = frame ? left / frame : 0;
            wav->unsigned8 = wav->width == 1;
            return 0;
        }
        at += 8 + bytes + (bytes & 1);
    }
    return -1;
}

static int parse_aiff(struct wav *wav, int compressed)
{
    uint8_t head[26];
    uint64_t at = 12;
    int have_format = 0;
    for (int i = 0; i < CHUNK_LIMIT && read_exact(wav, at, head, 8); i++) {
        uint32_t bytes = be(head + 4, 4);
        if (!memcmp(head, "COMM", 4)) {
            if (bytes < 18 || !read_exact(wav, at + 8, head, bytes < 22 ? bytes : 22))
                return -1;
            wav->channels = (uint16_t)be(head, 2);
            wav->frames = be(head + 2, 4);
            wav->bits = (uint16_t)be(head + 6, 2);
            wav->rate = extended(head + 8);
            wav->width = (uint16_t)((wav->bits + 7) / 8);
            wav->format = WAV_INTEGER;
            wav->big_endian = 1;
            if (compressed) {
                if (bytes < 22)
                    return -1;
                const uint8_t *type = head + 18;
                if (!memcmp(type, "sowt", 4)) {
                    wav->big_endian = 0;
                } else if (!memcmp(type, "fl32", 4) || !memcmp(type, "FL32", 4)) {
                    wav->format = WAV_FLOAT;
                    wav->width = 4;
                    wav->bits = 32;
                } else if (!memcmp(type, "fl64", 4) || !memcmp(type, "FL64", 4)) {
                    wav->format = WAV_FLOAT;
                    wav->width = 8;
                    wav->bits = 64;
                } else if (memcmp(type, "NONE", 4)) {
                    return -1;
                }
            }
            have_format = 1;
        } else if (!memcmp(head, "SSND", 4) && have_format) {
            if (!read_exact(wav, at + 8, head, 4))
                return -1;
            wav->data = at + 16 + be(head, 4);
            uint32_t frame = (uint32_t)wav->width * wav->channels;
            uint64_t fit = frame && wav->size > wav->data ? (wav->size - wav->data) / frame : 0;
            if (wav->frames > fit)
                wav->frames = fit;
            return 0;
        }
        at += 8 + bytes + (bytes & 1);
    }
    return -1;
}

int wav_parse(struct wav *wav)
{
    uint8_t head[12];
    int status;
    if (!read_exact(wav, 0, head, 12))
        return -1;
    wav->riff = !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WAVE", 4);
    if (wav->riff)
        status = parse_riff(wav);
    else if (!memcmp(head, "FORM", 4) && !memcmp(head + 8, "AIFF", 4))
        status = parse_aiff(wav, 0);
    else if (!memcmp(head, "FORM", 4) && !memcmp(head + 8, "AIFC", 4))
        status = parse_aiff(wav, 1);
    else
        return -1;
    if (status || !wav->frames || !wav->rate || !wav->channels)
        return -1;
    if (wav->format == WAV_INTEGER) {
        if (wav->width < 1 || wav->width > 4)
            return -1;
        wav->depth = wav->width <= 2 ? 16 : wav->width == 3 ? 24 : 30;
    } else if (wav->format == WAV_FLOAT) {
        if (wav->width != 4 && wav->width != 8)
            return -1;
        wav->depth = 30;
    } else {
        return -1;
    }
    if (wav->channels > CODEC_PLANES)
        return WAV_REFUSED;
    return 0;
}

int wav_stock(const struct wav *wav)
{
    return wav->riff && !wav->extensible && !wav->big_endian && wav->format == WAV_INTEGER &&
           wav->width <= 2 &&
           wav->channels <= 2 && wav->rate >= 8000 && wav->rate <= CODEC_RATE_MAX;
}

/* ---- the framer ---- */

int wav_next(struct wav *wav, uint8_t *data, uint32_t bytes, uint64_t offset,
             struct codec_chunk *out)
{
    uint32_t frame = (uint32_t)wav->width * wav->channels;
    (void)data;
    if (offset < wav->data) {
        /* The header and whatever else lies before the samples. */
        uint64_t left = wav->data - offset;
        out->consumed = left < bytes ? (uint32_t)left : bytes;
        return 0;
    }
    uint64_t at = (offset - wav->data) / frame;
    if (at >= wav->frames) {
        out->consumed = bytes; /* past the samples: a trailing chunk */
        return 0;
    }
    uint64_t left = wav->frames - at;
    uint32_t block = wav->decoded_block ? wav->decoded_block : WAV_CHUNK_FRAMES;
    uint32_t frames = left < block ? (uint32_t)left : block;
    if (bytes < frames * frame) {
        out->consumed = 0;
        return 0;
    }
    out->start = 0;
    out->bytes = out->consumed = frames * frame;
    out->frame = at;
    out->frames = frames;
    return 1;
}

int wav_seek(struct wav *wav, uint64_t frame, uint64_t *offset, uint64_t *start)
{
    if (frame >= wav->frames)
        frame = wav->frames - 1;
    frame -= frame % (wav->decoded_block ? wav->decoded_block : WAV_CHUNK_FRAMES); /* chunks keep their places across seeks */
    *offset = wav->data + frame * wav->width * wav->channels;
    *start = frame;
    return 0;
}

/* ---- the decoder ---- */

/* Retain the 29 fraction bits that can reach the output. At exponent
 * zero or higher (bias removed), even the hidden bit clips to full scale. */
static inline int32_t from_float(uint32_t sign, int shift, uint32_t fraction)
{
    uint32_t significand = FULL_SCALE | (fraction & (FULL_SCALE - 1));
    int32_t value = shift <= 0 ? FULL_SCALE : shift > 29 ? 0 : (int32_t)(significand >> shift);
    return sign ? -value : value;
}

static inline int32_t from_float32(uint32_t bits)
{
    return from_float(bits >> 31, 127 - (int)(bits >> 23 & 0xff), bits << 6);
}

static inline int32_t from_float64(uint32_t high, uint32_t low)
{
    return from_float(high >> 31, 1023 - (int)(high >> 20 & 0x7ff), high << 9 | low >> 23);
}

/* A chunk may begin at any byte. Check once so GCC can merge the
 * byte loads into ARM word loads only where alignment permits it. */
#define CONVERT_FRAMES(source, width, expr)                                                   \
    do {                                                                                      \
        const uint8_t *p = (source);                                                          \
        if (right) {                                                                          \
            for (; frames--; p += 2 * (width)) {                                              \
                *left++ = expr(p);                                                            \
                *right++ = expr(p + (width));                                                 \
            }                                                                                 \
        } else {                                                                              \
            for (; frames--; p += (width))                                                    \
                *left++ = expr(p);                                                            \
        }                                                                                     \
    } while (0)

#define CONVERTER(name, width, expr)                                                          \
    static void name(const uint8_t *at, int32_t *left, int32_t *right, uint32_t frames)       \
    {                                                                                         \
        if ((width) >= 4 && ((uintptr_t)at & 3) == 0)                                         \
            CONVERT_FRAMES(__builtin_assume_aligned(at, 4), width, expr);                     \
        else                                                                                  \
            CONVERT_FRAMES(at, width, expr);                                                  \
    }

#define LE32(at) \
    ((uint32_t)(at)[0] | (uint32_t)(at)[1] << 8 | (uint32_t)(at)[2] << 16 | (uint32_t)(at)[3] << 24)
#define BE32(at) \
    ((uint32_t)(at)[3] | (uint32_t)(at)[2] << 8 | (uint32_t)(at)[1] << 16 | (uint32_t)(at)[0] << 24)
#define U8(at) (((int32_t)(at)[0] - 128) * 256)
#define S8(at) ((int32_t)(int8_t)(at)[0] * 256)
#define S16LE(at) ((int32_t)(int16_t)((at)[0] | (at)[1] << 8))
#define S16BE(at) ((int32_t)(int16_t)((at)[1] | (at)[0] << 8))
#define S24LE(at) \
    ((int32_t)((uint32_t)(at)[0] << 8 | (uint32_t)(at)[1] << 16 | (uint32_t)(at)[2] << 24) >> 8)
#define S24BE(at) \
    ((int32_t)((uint32_t)(at)[2] << 8 | (uint32_t)(at)[1] << 16 | (uint32_t)(at)[0] << 24) >> 8)
#define S32LE(at) ((int32_t)LE32(at) >> 2)
#define S32BE(at) ((int32_t)BE32(at) >> 2)
#define F32LE(at) from_float32(LE32(at))
#define F32BE(at) from_float32(BE32(at))
#define F64LE(at) from_float64(LE32((at) + 4), LE32(at))
#define F64BE(at) from_float64(BE32(at), BE32((at) + 4))

CONVERTER(convert_u8, 1, U8)
CONVERTER(convert_s8, 1, S8)
CONVERTER(convert_s16le, 2, S16LE)
CONVERTER(convert_s16be, 2, S16BE)
CONVERTER(convert_s24le, 3, S24LE)
CONVERTER(convert_s24be, 3, S24BE)
CONVERTER(convert_s32le, 4, S32LE)
CONVERTER(convert_s32be, 4, S32BE)
CONVERTER(convert_f32le, 4, F32LE)
CONVERTER(convert_f32be, 4, F32BE)
CONVERTER(convert_f64le, 8, F64LE)
CONVERTER(convert_f64be, 8, F64BE)

wav_converter wav_converter_for(const struct wav *wav)
{
    int big = wav->big_endian;
    if (wav->format == WAV_FLOAT)
        return wav->width == 4 ? (big ? convert_f32be : convert_f32le)
                               : (big ? convert_f64be : convert_f64le);
    switch (wav->width) {
    case 1:
        return wav->unsigned8 ? convert_u8 : convert_s8;
    case 2:
        return big ? convert_s16be : convert_s16le;
    case 3:
        return big ? convert_s24be : convert_s24le;
    default:
        return big ? convert_s32be : convert_s32le;
    }
}

int wav_decode_pcm16(struct wav_decoder *d, const uint8_t *chunk, uint32_t bytes,
                     const int16_t **pcm)
{
    const struct wav *wav = &d->wav;
    uint32_t frames = bytes / (wav->width * wav->channels);
    if (frames > WAV_CHUNK_FRAMES)
        frames = WAV_CHUNK_FRAMES;
    uint32_t samples = frames * wav->channels;
    int16_t *out = (int16_t *)(void *)d->planes[0];
    if (wav->width == 1) {
        int bias = wav->unsigned8 ? 128 : 0;
        for (uint32_t i = 0; i < samples; i++)
            out[i] = (int16_t)((chunk[i] - bias) * 256);
    } else if (wav->big_endian) {
        uint32_t i = 0;
        if (((uintptr_t)chunk & 3) == 0) {
            const uint8_t *at = __builtin_assume_aligned(chunk, 4);
            /* Swap bytes within each halfword, preserving channel order. */
            for (uint32_t j = 0; j < samples / 2; j++, at += 4) {
                uint32_t pair = LE32(at);
                d->planes[0][j] = (int32_t)(((pair & 0x00ff00ff) << 8) |
                                            ((pair >> 8) & 0x00ff00ff));
            }
            i = samples & ~1u;
        }
        for (; i < samples; i++)
            out[i] = S16BE((chunk + i * 2));
    } else {
        memcpy(out, chunk, samples * sizeof *out);
    }
    *pcm = out;
    return (int)frames;
}

int wav_decode(struct wav_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes)
{
    const struct wav *wav = &d->wav;
    uint32_t frame = (uint32_t)wav->width * wav->channels, got = bytes / frame;
    if (got > WAV_CHUNK_FRAMES)
        got = WAV_CHUNK_FRAMES;
    d->convert(chunk, d->planes[0], wav->channels > 1 ? d->planes[1] : 0, got);
    planes[0] = d->planes[0];
    planes[1] = d->planes[wav->channels > 1];
    return (int)got;
}
