/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef COVER_CORNERS_H
#define COVER_CORNERS_H
#include "rv_api.h"
#include <stdint.h>

/* The corners of the large covers: Now Playing's, tilted or flat, and Cover
 * Flow's. The setting is Theme (what the look says; stock is square), Square or
 * Rounded. */
enum { CORNERS_THEME, CORNERS_SQUARE, CORNERS_ROUNDED, CORNERS };

/* The side of a cover's picture, the measure of its radius. */
enum { COVER_SIDE = 128 };

extern const rv_text_id cover_corners_labels[CORNERS];
extern const rv_text_id cover_corners_captions[CORNERS];
/* The caption of the setting while its module did not load, or NULL. */
const char *cover_corners_trouble(const struct rv_context *ctx, uint32_t value);
void cover_corners_set(int choice);
/* The radius in pixels of the cover's picture, 0 for square corners. */
int cover_corners_radius(void);
/* The corners ease into the sides: x^3 + y^3 = reach^3. One looks as round as a
 * circle of the radius and starts this many pixels from the corner. The largest
 * radii turn into a circle, in cover_corners_round of ROUND_STEPS (corner.h). */
int cover_corners_reach(void);
int cover_corners_round(void);
/* Rounds the covers in space while there is a radius. */
void cover_corners_follow(void);
/* Smooths the edges of the tilted cover in Now Playing's picture, Apple's pixel buffer
 * `buffer`; 0 when the cover drawn last has square corners. */
int cover_corners_smooth(void *buffer);

/* The corners module, as corners_service and ../shared/cover_curve.h describe. */
void corners_follow(int reach, int round);
const uint16_t *corners_drops(void);
const struct cover_quad *corners_quad(void);
void corners_blend(void);

#endif
