/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef FLAC_SM1_PACKET_H
#define FLAC_SM1_PACKET_H
#include "flac.h"
#include "flac_dma.h"
#include "rv_api.h"

int flac_sm1_supports(const struct codec_format *format);
int flac_sm1_start(void **state, const struct codec_format *format, const void *framer);
int flac_sm1_packet(void *state, const struct codec_packet_source *input,
                    uint8_t **data, uint32_t *bytes, uint64_t *first, uint32_t *frames);
void flac_sm1_reset(void *state, uint64_t start);
void flac_sm1_stop(void *state);
extern const struct sm1_image flac_sm1_image;
extern const struct codec_sm1_decoder flac_sm1;
extern struct flac_dma *flac_dma; /* the main module's */
extern rv_extension_handle flac_self;
#endif
