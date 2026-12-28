/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CODEC_DECODE_H
#define CODEC_DECODE_H
#include "codec.h"

const struct codec_sm1_decoder *codec_sm1_for(const struct codec *codec);
const struct sm1_image *decoder_native_image(void);
/* 1 when the decoder hands the coprocessor PCM packets for `format`, 0 when the
 * codec has packets of its own. While the codec's framer is open. */
int decoder_plays_pcm(const struct codec *codec, const struct codec_format *format);
codec_interleaved_decoder decoder_interleaved_for(const struct codec *codec);
codec_pcm16_decoder decoder_pcm16_for(const struct codec *codec);

/* Stops the live decoder when it belongs to `codec`, or to any codec for
 * NULL.
 * UI task, with playback stopped. */
void decoder_release(const struct codec *codec);

/* Select native MeCCA mode 3 for streams opened by a format extension. */
uint32_t decoder_on_select(uint32_t slot, uint32_t format, const void *hook);

#endif
