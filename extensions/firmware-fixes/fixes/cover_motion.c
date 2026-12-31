/* SPDX-License-Identifier: GPL-3.0-only */

/* A wheel step in Cover Flow gives each cover a new place. The firmware starts a new
 * ease-out from where the cover is, at full speed, and takes the time after the last
 * picture was drawn as its start. The covers pulse with every step and fall behind the
 * wheel. Here a cover keeps its speed and goes on from the time of the last picture.
 *
 * Apple's timer and target stay in use. A cover belongs to this file while its timer has
 * the start that was set here. Opening, closing, turning over and Now Playing set their
 * own. */

#include "../fix.h"
#include "cover_motion.h"
#include "osos-2.0.5.h"

enum {
    /* CoverFlowList has 23 covers, in the row and in reserve. */
    COVERS = 24,
    VALUES = 6,
    /* The turn is in the last three values. It follows the second ease. */
    TURN = 3,
    /* After a longer pause the time of the last pass is too old for a start. */
    REST_MS = 100,
};

struct moving_cover {
    uint8_t *cover;
    uint32_t start_ms;
    /* The pass in which the firmware last updated the cover. A cover from an earlier
     * pass may be freed. */
    uint32_t seen_ms;
    int32_t speed[VALUES];
};

/* No time of the firmware's clock. */
#define CLOCK_NEVER UINT32_MAX

static struct moving_cover covers[COVERS];

static uint32_t now_ms(void)
{
    return RV_FIELD(AnimationManager_Instance, AnimationManager_now_ms, uint32_t);
}

static int32_t *start_value(uint8_t *cover, int i)
{
    return &RV_FIELD(cover,
                     CoverFlowCover_start_nodes + i * AnimationNode_bytes +
                         AnimationNode_value,
                     int32_t);
}

static int32_t *target_value(uint8_t *cover, int i)
{
    return &RV_FIELD(
        cover, CoverFlowCover_end_nodes + i * AnimationNode_bytes + AnimationNode_value,
        int32_t);
}

static int32_t *value(uint8_t *cover, int i)
{
    uint8_t *renderer = RV_FIELD(cover, CoverFlowCover_renderer, uint8_t *);
    uint8_t *node = RV_FIELD(renderer, ArtworkRenderer_x + i * 4, uint8_t *);
    return &RV_FIELD(node, AnimationNode_value, int32_t);
}

static uint32_t start_of(const uint8_t *cover)
{
    const uint8_t *renderer = RV_FIELD(cover, CoverFlowCover_renderer, const uint8_t *);
    return RV_FIELD(renderer, AnimationTimer_start_ms, uint32_t);
}

/* The middle cover turns faster than it moves. */
static uint32_t factor_of(const uint8_t *cover, int i)
{
    return i < TURN
               ? COVER_MOTION_ONE
               : RV_FIELD(cover, CoverFlowCover_angle_progress + AnimationScale_factor,
                          uint32_t);
}

/* Closing sets a start in the past, which can be the one of the last step. */
static int was_moved(const uint8_t *cover)
{
    uint8_t state = RV_FIELD(cover, CoverFlowCover_state, uint8_t);
    return state == CoverFlowCoverState_Retarget ||
           state == CoverFlowCoverState_Initialized;
}

/* The cover has to exist. */
static struct moving_cover *find(const uint8_t *cover)
{
    for (int i = 0; i < COVERS; i++)
        if (covers[i].cover == cover)
            return covers[i].start_ms == start_of(cover) && was_moved(cover)
                       ? &covers[i]
                       : NULL;
    return NULL;
}

/* The entry of a cover, or the one that has been still for longest. */
static struct moving_cover *entry_for(uint8_t *cover, uint32_t start_ms)
{
    struct moving_cover *oldest = covers;
    for (int i = 0; i < COVERS; i++) {
        if (covers[i].cover == cover)
            return &covers[i];
        if (!covers[i].cover)
            oldest = &covers[i];
        else if (oldest->cover && cover_motion_since(covers[i].start_ms, start_ms) >
                                      cover_motion_since(oldest->start_ms, start_ms))
            oldest = &covers[i];
    }
    oldest->cover = cover;
    oldest->seen_ms = CLOCK_NEVER;
    return oldest;
}

static struct cover_motion motion(struct moving_cover *moving, int i, uint32_t ms)
{
    uint8_t *cover = moving->cover;
    uint32_t phase = cover_motion_phase(ms, factor_of(cover, i));
    return cover_motion_at(*start_value(cover, i), *target_value(cover, i),
                           moving->speed[i], phase);
}

static void retarget(uint8_t *cover, uint32_t start_ms, int delta, const void *next)
{
    if (cover_motion_since(now_ms(), start_ms) <= REST_MS)
        start_ms = now_ms();
    int32_t speed[VALUES] = {0};
    uint32_t factor = factor_of(cover, TURN);
    struct moving_cover *moving = find(cover);
    if (moving) {
        for (int i = 0; i < VALUES; i++) {
            struct cover_motion at =
                motion(moving, i, cover_motion_since(moving->start_ms, start_ms));
            *value(cover, i) = at.value;
            speed[i] = at.speed;
        }
    }
    rv_hook_next(next, (uint32_t)cover, start_ms, (uint32_t)delta, 0, 0, 0);
    moving = entry_for(cover, start_ms);
    moving->start_ms = start_ms;
    for (int i = 0; i < VALUES; i++)
        moving->speed[i] =
            i < TURN ? speed[i]
                     : cover_motion_with_factor(speed[i], factor, factor_of(cover, i));
}

/* A cover that joins the row takes its start and its values from the one beside it. */
static void join(uint8_t *cover, uint8_t *beside, int places, const void *next)
{
    rv_hook_next(next, (uint32_t)cover, (uint32_t)beside, (uint32_t)places, 0, 0, 0);
    const struct moving_cover *model = find(beside);
    if (!model)
        return;
    int32_t speed[VALUES];
    for (int i = 0; i < VALUES; i++)
        speed[i] = cover_motion_with_factor(model->speed[i], factor_of(beside, i),
                                            factor_of(cover, i));
    struct moving_cover *moving = entry_for(cover, model->start_ms);
    moving->start_ms = start_of(cover);
    for (int i = 0; i < VALUES; i++)
        moving->speed[i] = speed[i];
}

/* The firmware goes through the covers that exist ahead of each picture. */
static void ease_out(uint8_t *ease, const void *next)
{
    rv_hook_next(next, (uint32_t)ease, 0, 0, 0, 0, 0);
    if (RV_FIELD(ease, AnimationEase_exponent, const uint8_t *) !=
        CoverFlow_EaseExponent)
        return;
    for (int i = 0; i < COVERS; i++)
        if (covers[i].cover == ease - CoverFlowCover_ease_out)
            covers[i].seen_ms = now_ms();
}

/* Ahead of the places where covers join and leave the row and are drawn. */
static uint32_t place_covers(uint32_t bits, const void *next)
{
    for (int i = 0; i < COVERS; i++) {
        struct moving_cover *moving = &covers[i];
        if (!moving->cover || moving->seen_ms != now_ms())
            continue;
        moving->seen_ms = CLOCK_NEVER;
        uint8_t *cover = moving->cover;
        if (find(cover) != moving)
            continue;
        uint32_t ms = cover_motion_since(moving->start_ms, now_ms());
        for (int n = 0; n < VALUES; n++)
            *value(cover, n) = motion(moving, n, ms).value;
        /* Covers at rest are drawn in another way. */
        RV_FIELD(cover, CoverFlowCover_ease_out + AnimationNode_value, int32_t) =
            cover_motion_progress(cover_motion_phase(ms, COVER_MOTION_ONE));
    }
    return rv_hook_next(next, bits, 0, 0, 0, 0, 0);
}

static const struct rv_hook hooks[] = {
    RV_HOOK_FILTER(RV_SITE_CoverFlowList_Scroll_Retarget_call, retarget),
    RV_HOOK_FILTER(RV_SITE_CoverFlowCover_InitializeBeside_entry, join),
    RV_HOOK_FILTER(RV_SITE_AnimationEaseOut_Update_slot, ease_out),
    /* cover_tiles clears the picture itself and ends the chain. */
    RV_HOOK_FILTER_AT(RV_SITE_CoverFlowView_RenderFrame_ClearColor_call, place_covers,
                      -10),
};

const struct fix cover_motion = FIX(hooks);
