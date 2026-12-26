/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef FLAC_DMA_H
#define FLAC_DMA_H
#include <stdint.h>

/* The packet the coprocessor reads. The main module's service, so that it
 * stays when the decoder module unloads: a frame that never reported its end
 * can still read it. Only the next packet replaces it, and codec_unbind stops
 * playback before the main module frees it. */
struct flac_dma {
    void *allocation;
    uint8_t *data;
    uint32_t capacity;
};

#endif
