/* SPDX-License-Identifier: GPL-3.0-only */

/* A format extension whose code loads with the first file it opens. The main
 * module claims paths and hands the codec library a struct codec made of the
 * functions of codec_module.c. Those load the manual module `decoder`, whose
 * service is a struct codec_module, and call the format's own functions in it.
 * Its Makefile compiles shared/codec_module.c into the main module. */

#ifndef SHARED_CODEC_MODULE_H
#define SHARED_CODEC_MODULE_H
#include "codec.h"
#include "rv_api.h"

enum { CODEC_MODULE = 1 }; /* the index of `decoder` in the manifest */

/* What the module holds: its framer and decoder, the packed output of
 * codec_service or NULL, and the SM1 decoder or NULL. */
struct codec_module {
    struct codec_framer framer;
    struct codec_decoder decoder;
    codec_pcm16_decoder pcm16;
    const struct codec_sm1_decoder *sm1;
    codec_interleaved_decoder interleaved;
};

/* The framer and decoder of the struct codec. */
#define CODEC_MODULE_FRAMER                                                            \
    {codec_module_open, codec_module_next, codec_module_seek, codec_module_close}
#define CODEC_MODULE_DECODER                                                           \
    {codec_module_start, codec_module_decode, codec_module_reset, codec_module_stop}

/* `sniff`: 0 for a claimed file of another format, which then loads nothing;
 * NULL when the name settles it. */
void codec_module_init(rv_extension_handle self,
                       int (*sniff)(struct codec_stream *stream));

/* Loads the module and keeps it. With CODEC_MODULE_STAY defined. UI task. */
void codec_module_stay(void);

/* 1 when the first packet of an Ogg file begins with `magic`. */
int codec_module_ogg_begins(struct codec_stream *stream, const char *magic,
                            uint32_t bytes);

enum codec_open_result codec_module_open(struct codec_stream *stream,
                                         struct codec_format *format, void **state);
int codec_module_next(void *state, uint8_t *data, uint32_t bytes, uint64_t offset,
                      struct codec_chunk *out);
int codec_module_seek(void *state, uint64_t frame, uint64_t *offset,
                      uint64_t *start_frame);
void codec_module_close(void *state);
int codec_module_start(void **state, const struct codec_format *format,
                       const void *framer);
int codec_module_decode(void *state, const uint8_t *chunk, uint32_t bytes,
                        int32_t **planes, int *more);
void codec_module_reset(void *state, uint64_t start);
void codec_module_stop(void *state);

int codec_module_pcm16(void *state, const uint8_t *chunk, uint32_t bytes,
                       const int16_t **pcm, int *more);

int codec_module_interleaved(void *state, const uint8_t *chunk, uint32_t bytes,
                             const int32_t **pcm, int *more);

/* For codec_bind_sm1: its image is the module's while that is loaded. */
extern struct codec_sm1_decoder codec_module_sm1;

#endif
