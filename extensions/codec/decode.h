/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef CODEC_DECODE_H
#define CODEC_DECODE_H
#include "codec.h"

/* Stops the live decoder when it belongs to `codec`, or to any codec for
 * NULL, and leaves Apple's decoder slot without a pointer into the library.
 * UI task, with playback stopped. */
void decoder_release(const struct codec *codec);

/* The filter on Apple's decoder selection: installs the library's decoder
 * for a stream of the library's parsers. */
uint32_t decoder_on_select(uint32_t slot, uint32_t format, const void *hook);

#endif
