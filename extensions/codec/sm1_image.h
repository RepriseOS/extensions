/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef CODEC_SM1_IMAGE_H
#define CODEC_SM1_IMAGE_H
#include <stdint.h>
struct sm1_lane {
    uint32_t row;
    const struct sm1_lane *next;
    uint32_t rows;
    const uint32_t *words;
};
struct sm1_section {
    uint8_t kind, pass;
    uint16_t reserved;
    uint32_t words;
    const struct sm1_lane *lanes;
};
struct sm1_image {
    uint32_t count;
    const struct sm1_section *sections;
};
#endif
