/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef HIRES_WAV_H
#define HIRES_WAV_H
#include "codec.h"
#include <stdint.h>

/* Frames per chunk. */
enum { WAV_CHUNK_FRAMES = 4096 };

/* An uncompressed WAV or AIFF stream: the header's facts, read through
 * `read`. */
struct wav {
    uint32_t (*read)(void *context, uint64_t offset, void *buffer, uint32_t bytes);
    void *context;
    uint64_t size;   /* of the file */
    uint64_t data;   /* the offset of the first sample */
    uint64_t frames; /* in the file */
    uint32_t rate;
    uint16_t decoded_block; /* zero uses WAV_CHUNK_FRAMES */
    uint16_t channels;
    uint16_t format;   /* WAV_INTEGER or WAV_FLOAT */
    uint16_t width;    /* bytes per sample */
    uint16_t bits;     /* significant bits per sample */
    uint8_t riff; /* a RIFF WAVE file, else AIFF or AIFC */
    uint8_t extensible; /* WAVE_FORMAT_EXTENSIBLE, which Apple's WAV parser rejects */
    uint8_t big_endian, unsigned8;
    uint8_t depth; /* of the decoded samples */
};

enum { WAV_INTEGER = 1, WAV_FLOAT = 3 };

/* 0 when the file is a WAV or AIFF stream this decoder plays, WAV_REFUSED
 * for one with more than two channels, else -1. */
enum { WAV_REFUSED = 1 };
int wav_parse(struct wav *wav);
/* 1 for a WAV file Apple's WAV parser plays itself. */
int wav_stock(const struct wav *wav);
/* The framer's next and seek, as codec_framer defines them: the header is
 * dropped, then WAV_CHUNK_FRAMES frames per chunk. */
int wav_next(struct wav *wav, uint8_t *data, uint32_t bytes, uint64_t offset,
             struct codec_chunk *out);
int wav_seek(struct wav *wav, uint64_t frame, uint64_t *offset, uint64_t *start);

/* Converts `frames` frames of interleaved samples at `at` into the planes;
 * `right` is NULL for mono. */
typedef void (*wav_converter)(const uint8_t *at, int32_t *left, int32_t *right, uint32_t frames);
/* The converter for a stream's sample layout. */
wav_converter wav_converter_for(const struct wav *wav);

/* The decoder: the header's facts, read at start, their converter and two
 * planes of WAV_CHUNK_FRAMES. */
struct wav_decoder {
    struct wav wav;
    wav_converter convert;
    int32_t *planes[CODEC_PLANES];
};

/* One chunk into planes: its frames. */
int wav_decode_pcm16(struct wav_decoder *d, const uint8_t *chunk, uint32_t bytes,
                     const int16_t **pcm);
int wav_decode(struct wav_decoder *d, const uint8_t *chunk, uint32_t bytes, int32_t **planes);

#endif
