/* SPDX-License-Identifier: GPL-3.0-only */

/* After each frame Window_SwapBuffers copies the shown picture into the
 * buffer the next frame draws into, all 300 KB of it. Both buffers were equal
 * before the frame, so only the part drawn since the last swap differs. This
 * collects that part and copies it alone. The first swap of a pair of buffers
 * copies everything.
 *
 * Before the display reads a frame, Apple cleans the data cache for each line
 * of the picture. The cache holds 16 KB, so for a larger range this cleans
 * the whole cache instead. Built as ARM (main_ARM_SOURCES). */

#include "osos-2.0.5.h"
#include "../fix.h"

enum { CACHE_BYTES = 16 * 1024, PAIRS = 4 };

struct rect {
    int32_t top, left, bottom, right;
};

/* Two buffers of one window that held the same picture after the last swap,
 * and what was drawn into `drawn` since. */
struct pair {
    const uint8_t *drawn, *other;
    uint32_t stride, height;
    struct rect damage;
};
static struct pair pairs[PAIRS];
static unsigned int next_pair;

static struct pair *find(const uint8_t *drawn)
{
    for (struct pair *pair = pairs; pair < pairs + PAIRS; pair++)
        if (pair->drawn && pair->drawn == drawn)
            return pair;
    return NULL;
}

static int32_t clamp(int32_t value, int32_t low, int32_t high)
{
    return value < low ? low : value > high ? high : value;
}

static void add_damage(const uint8_t *bitmap, struct rect rect)
{
    struct pair *pair =
        bitmap ? find(RV_FIELD(bitmap, Bitmap_pixels, const uint8_t *)) : NULL;
    if (!pair)
        return;
    if (RV_FIELD(bitmap, Bitmap_bits_per_pixel, uint32_t) != 32) {
        pair->drawn = pair->other = NULL;
        return;
    }
    const struct rect *bounds = (const struct rect *)(bitmap + Bitmap_bounds);
    pair->stride = RV_FIELD(bitmap, Bitmap_stride, uint32_t);
    pair->height = (uint32_t)(bounds->bottom - bounds->top);
    int32_t width = bounds->right - bounds->left;
    rect.top = clamp(rect.top - bounds->top, 0, (int32_t)pair->height);
    rect.bottom = clamp(rect.bottom - bounds->top, 0, (int32_t)pair->height);
    rect.left = clamp(rect.left - bounds->left, 0, width);
    rect.right = clamp(rect.right - bounds->left, 0, width);
    if (rect.top >= rect.bottom || rect.left >= rect.right)
        return;
    struct rect *damage = &pair->damage;
    if (damage->top >= damage->bottom) {
        *damage = rect;
        return;
    }
    if (rect.top < damage->top)
        damage->top = rect.top;
    if (rect.left < damage->left)
        damage->left = rect.left;
    if (rect.bottom > damage->bottom)
        damage->bottom = rect.bottom;
    if (rect.right > damage->right)
        damage->right = rect.right;
}

void frame_copy_changed(const uint8_t *bitmap, const int32_t rect[4])
{
    add_damage(bitmap, (struct rect){rect[0], rect[1], rect[2], rect[3]});
}

static void on_redraw(uint8_t *window, const struct rect *rect, const void *next)
{
    add_damage(RV_FIELD(window, Window_draw_bitmap, const uint8_t *), *rect);
    rv_hook_next(next, (uint32_t)window, (uint32_t)rect, 0, 0, 0, 0);
}

static void add_context_damage(const uint8_t *context, const struct rect *rect)
{
    int32_t x = RV_FIELD(context, GraphicsContext_origin_x, int32_t);
    int32_t y = RV_FIELD(context, GraphicsContext_origin_y, int32_t);
    struct rect moved = {rect->top + y, rect->left + x, rect->bottom + y,
                         rect->right + x};
    const uint8_t *bitmap = RV_FIELD(context, GraphicsContext_bitmap, const uint8_t *);
    add_damage(bitmap, moved);
    list_overdrawn(bitmap, (const int32_t *)&moved);
}

/* Some slides end by clearing the right part of the root window. */
static void on_clear_pane(uint8_t *context, const struct rect *rect, const void *next)
{
    add_context_damage(context, rect);
    rv_hook_next(next, (uint32_t)context, (uint32_t)rect, 0, 0, 0, 0);
}

/* A window without a display layer is copied into its parent's bitmap. */
static void on_copy_child(uint8_t *context, void *source,
                          const struct rect *source_rect, const struct rect *rect,
                          const void *next, uint32_t alpha, const void *fade_rect)
{
    add_context_damage(context, rect);
    rv_hook_next(next, (uint32_t)context, (uint32_t)source, (uint32_t)source_rect,
                 (uint32_t)rect, alpha, (uint32_t)fade_rect);
}

/* New buffers can reuse the memory of old ones. */
static void on_create_back_bitmap(uint8_t *window, const void *next)
{
    rv_hook_next(next, (uint32_t)window, 0, 0, 0, 0, 0);
    const uint8_t *bitmap = RV_FIELD(window, Window_bitmap, const uint8_t *);
    if (!bitmap)
        return;
    const uint8_t *pixels = RV_FIELD(bitmap, Bitmap_pixels, const uint8_t *);
    for (struct pair *pair = pairs; pair < pairs + PAIRS; pair++)
        if (pair->drawn == pixels || pair->other == pixels)
            pair->drawn = pair->other = NULL;
}

void copy_words(uint32_t *to, const uint32_t *from, uint32_t words)
{
    for (; words >= 8; words -= 8)
        __asm__ volatile("ldmia %1!, {r3-r6, r8-r10, r12}\n\t"
                         "stmia %0!, {r3-r6, r8-r10, r12}"
                         : "+r"(to), "+r"(from)
                         :
                         : "r3", "r4", "r5", "r6", "r8", "r9", "r10", "r12", "memory");
    while (words--)
        *to++ = *from++;
}

static void remember(const uint8_t *drawn, const uint8_t *other)
{
    struct pair *slot = NULL;
    for (struct pair *pair = pairs; pair < pairs + PAIRS; pair++) {
        if (pair->drawn == drawn || pair->drawn == other || pair->other == drawn ||
            pair->other == other)
            *pair = (struct pair){0};
        if (!slot && !pair->drawn)
            slot = pair;
    }
    if (!slot)
        slot = &pairs[next_pair++ % PAIRS];
    *slot = (struct pair){.drawn = drawn, .other = other};
}

/* WindowManager_DrawDebugText draws into the root window after each swap, so
 * everything is copied while it has text. */
static void *on_copy_frame(uint8_t *to, const uint8_t *from, uint32_t bytes,
                           const void *next)
{
    struct pair *pair = find(from);
    if (!pair || pair->other != to || WindowManager_debug_text[0] ||
        (pair->damage.bottom && pair->stride * pair->height != bytes)) {
        rv_hook_next(next, (uint32_t)to, (uint32_t)from, bytes, 0, 0, 0);
    } else {
        const struct rect *damage = &pair->damage;
        uint32_t offset =
            (uint32_t)damage->top * pair->stride + (uint32_t)damage->left * 4;
        uint32_t words = (uint32_t)(damage->right - damage->left);
        for (int32_t row = damage->top; row < damage->bottom; row++) {
            copy_words((uint32_t *)(to + offset), (const uint32_t *)(from + offset),
                       words);
            offset += pair->stride;
        }
    }
    remember(to, from);
    return to;
}

static void on_clean_surface(const void *pixels, uint32_t bytes, const void *next)
{
    if (bytes <= CACHE_BYTES) {
        rv_hook_next(next, (uint32_t)pixels, bytes, 0, 0, 0, 0);
        return;
    }
    /* Test and clean one line at a time until none is dirty, then drain the
     * write buffer. */
    __asm__ volatile("1: mrc p15, 0, r15, c7, c10, 3\n\t"
                     "bne 1b\n\t"
                     "mcr p15, 0, %0, c7, c10, 4"
                     :
                     : "r"(0)
                     : "cc", "memory");
}

static const struct rv_hook copy_hooks[] = {
    RV_HOOK_FILTER(RV_SITE_Window_Redraw_entry, on_redraw),
    RV_HOOK_FILTER(RV_SITE_Window_Present_CopyChild_call, on_copy_child),
    RV_HOOK_FILTER(RV_SITE_AnimationEndAction_Run_ClearPane_call, on_clear_pane),
    RV_HOOK_FILTER(RV_SITE_Window_CreateBackBitmap_entry, on_create_back_bitmap),
    RV_HOOK_FILTER(RV_SITE_Window_SwapBuffers_CopyFrame_branch, on_copy_frame),
};
const struct fix frame_copy = FIX(copy_hooks);

static const struct rv_hook clean_hooks[] = {
    RV_HOOK_FILTER(RV_SITE_DisplayLayer_SetPlanes_CleanRange_call, on_clean_surface),
};
const struct fix frame_clean = FIX(clean_hooks);
