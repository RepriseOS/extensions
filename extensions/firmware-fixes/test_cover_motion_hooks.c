/* SPDX-License-Identifier: GPL-3.0-only */

/* cover_motion on a model of the firmware's covers. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fix.h"

/* Pointers of the firmware lie 4 bytes apart. Here each one has a slot of its own. */
static struct {
    const void *base;
    uint32_t offset;
    uint8_t *pointer;
} slots[256];

static uint8_t **pointer_at(const void *base, uint32_t offset)
{
    for (int i = 0;; i++) {
        assert(i < 256);
        if (!slots[i].base) {
            slots[i].base = base;
            slots[i].offset = offset;
        }
        if (slots[i].base == base && slots[i].offset == offset)
            return &slots[i].pointer;
    }
}

#undef RV_FIELD
#define RV_FIELD(base, offset, type)                                                   \
    (*_Generic((type){0},                                                              \
         uint8_t *: pointer_at(base, offset),                                          \
         const uint8_t *: pointer_at(base, offset),                                    \
         default: (type *)((uint8_t *)(base) + (offset))))

#include "fixes/cover_motion.c"

enum { ONE = COVER_MOTION_ONE, ALBUM = 15 * ONE, PICTURE_MS = 33 };

static uint8_t manager[64];
void *AnimationManager_Instance = manager;
uint8_t CoverFlow_EaseExponent[4];

struct model {
    uint8_t cover[CoverFlowCover_bytes], renderer[256],
        nodes[VALUES][AnimationNode_bytes];
};

static struct model middle, beside, freed;
static int retarget_site, join_site, other_site;
static struct model *current;

static void build(struct model *m)
{
    memset(m, 0, sizeof *m);
    RV_FIELD(m->cover, CoverFlowCover_renderer, uint8_t *) = m->renderer;
    for (int i = 0; i < VALUES; i++)
        RV_FIELD(m->renderer, ArtworkRenderer_x + i * 4, uint8_t *) = m->nodes[i];
    RV_FIELD(m->cover + CoverFlowCover_ease_out, AnimationEase_exponent, uint8_t *) =
        CoverFlow_EaseExponent;
    RV_FIELD(m->cover, CoverFlowCover_angle_progress + AnimationScale_factor, int32_t) =
        ONE;
}

/* CoverFlowCover_Retarget and CoverFlowCover_InitializeBeside. */
uint32_t rv_hook_next(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                      uint32_t e, uint32_t f)
{
    uint8_t *cover = current ? current->cover : NULL;
    if (next == &retarget_site) {
        for (int i = 0; i < VALUES; i++) {
            *start_value(cover, i) = *value(cover, i);
            *target_value(cover, i) += (int32_t)c * ALBUM;
        }
        RV_FIELD(current->renderer, AnimationTimer_start_ms, uint32_t) = b;
        RV_FIELD(cover, CoverFlowCover_state, uint8_t) = CoverFlowCoverState_Retarget;
    } else if (next == &join_site) {
        for (int i = 0; i < VALUES; i++) {
            *value(cover, i) = *value(middle.cover, i) + (int32_t)c * ALBUM;
            *start_value(cover, i) = *start_value(middle.cover, i) + (int32_t)c * ALBUM;
            *target_value(cover, i) =
                *target_value(middle.cover, i) + (int32_t)c * ALBUM;
        }
        RV_FIELD(current->renderer, AnimationTimer_start_ms, uint32_t) =
            start_of(middle.cover);
        RV_FIELD(cover, CoverFlowCover_state, uint8_t) =
            CoverFlowCoverState_Initialized;
    }
    return 0;
}

static uint32_t clock_ms = COVER_MOTION_CLOCK_END - 500;

/* The start of a picture: the firmware updates the covers that exist. */
static void picture(struct model *a, struct model *b)
{
    clock_ms = (clock_ms + PICTURE_MS) % (COVER_MOTION_CLOCK_END + 1);
    RV_FIELD(manager, AnimationManager_now_ms, uint32_t) = clock_ms;
    if (a)
        ease_out(a->cover + CoverFlowCover_ease_out, &other_site);
    if (b)
        ease_out(b->cover + CoverFlowCover_ease_out, &other_site);
    place_covers(0, &other_site);
}

/* A wheel step after the picture was drawn. */
static void wheel(struct model *m, int delta)
{
    current = m;
    int32_t before = *value(m->cover, 0);
    retarget(m->cover, (clock_ms + 25) % (COVER_MOTION_CLOCK_END + 1), delta,
             &retarget_site);
    assert(abs(*value(m->cover, 0) - before) <= 1);
}

static int32_t place(const struct model *m)
{
    return *value((uint8_t *)m->cover, 0);
}

static int32_t shown(const struct model *m)
{
    return RV_FIELD(m->cover, CoverFlowCover_ease_out + AnimationNode_value, int32_t);
}

/* Steps that come every third picture move the cover at a steady speed. */
static void test_steady_turn(int direction)
{
    double sum = 0, change = 0, last = 0;
    int32_t from = place(&middle);
    for (int i = 0; i < 90; i++) {
        picture(&middle, NULL);
        double moved = place(&middle) - from;
        from = place(&middle);
        if (i > 45) {
            sum += fabs(moved);
            change += fabs(moved - last);
        }
        last = moved;
        if (i % 3 == 0)
            wheel(&middle, direction);
    }
    assert(change / sum < 0.15);
    assert(shown(&middle) < ONE * 995 / 1000);
}

/* A cover that joins during the turn keeps its distance to its neighbour. */
static void test_join(void)
{
    current = &beside;
    join(beside.cover, middle.cover, 1, &join_site);
    for (int i = 0; i < 40; i++) {
        picture(&middle, &beside);
        assert(abs(place(&beside) - place(&middle) - ALBUM) <= 1);
    }
    assert(place(&middle) == *target_value(middle.cover, 0));
    assert(shown(&middle) == ONE);
}

/* A cover the firmware does not update may be freed. */
static void test_freed(void)
{
    wheel(&freed, 1);
    picture(&freed, NULL);
    wheel(&freed, 1);
    struct model copy;
    memset(&freed, 0xa5, sizeof freed);
    for (int i = 0; i < 256; i++)
        if (slots[i].base == freed.cover || slots[i].base == freed.renderer)
            slots[i].pointer = NULL;
    copy = freed;
    picture(NULL, NULL);
    picture(&middle, NULL);
    assert(!memcmp(&copy, &freed, sizeof freed));
}

/* Other animations of a cover are left to the firmware, also with the same start. */
static void test_other_states(void)
{
    wheel(&middle, 1);
    picture(&middle, NULL);
    RV_FIELD(middle.cover, CoverFlowCover_state, uint8_t) = CoverFlowCoverState_MoveOut;
    *value(middle.cover, 0) = 12345;
    picture(&middle, NULL);
    assert(place(&middle) == 12345);
}

int main(void)
{
    build(&middle);
    build(&beside);
    build(&freed);
    test_steady_turn(1);
    test_join();
    test_steady_turn(-1);
    test_freed();
    test_other_states();
    puts("cover motion hooks: ok");
}
