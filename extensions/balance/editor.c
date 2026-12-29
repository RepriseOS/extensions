/* SPDX-License-Identifier: GPL-3.0-only */

/* The Balance screen: the stereo image as a half disc, Left and Right at its
 * arms, with a lobe whose arm on the quieter ear's side shrinks as that ear is
 * turned down, so the image leans towards the louder ear. The wheel moves the
 * position, holding Select puts it back to Center and Menu steps back out.
 * Every change plays at once. */

#include "rv_canvas.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "shared.h"

static rv_extension_handle self;

enum { DEPTHS = 1 }; /* the wheel edits the one value */

enum {
    FIELD_HEIGHT = 27, /* Balance, title left and value right, on the bottom edge */
    FIELD_GAP = 12,    /* the baseline of the half disc to the field row */
    RADIUS = 110,
    TAG_RADIUS = RADIUS + 14, /* the L and R tags sit just outside the arc */
    TAG_SCALE = 7, /* a gain in Q15 shifted down to Q8 for the place of a tag or edge */
    TAG_SIZE = 18,
};

static struct rv_editor editor;

static int position(void)
{
    return rv_clamp(rv_setting_int_get(self, KEY_BALANCE), 0, BALANCE_STEPS - 1);
}

static int isqrt(int n)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= n)
        r++;
    return r;
}

/* A tag centred on (x, y). */
static void tag(const struct rv_canvas *c, int x, int y, const char *text)
{
    rv_canvas_text(c, x - TAG_SIZE / 2, y - TAG_SIZE / 2, TAG_SIZE, TAG_SIZE, text, 0,
                   RV_ALIGN_CENTER, RV_CANVAS_COLOR_ACCENT);
}

/* The tag of one ear out past the arc on its lobe arm, whose tangent from the
 * centre line is the ear's gain; a muted ear's arm lies on the centre line, so
 * its tag keeps a little to its side. */
static void tag_on_arm(const struct rv_canvas *c, int baseline, int gain, int left,
                       const char *text)
{
    int w = gain >> TAG_SCALE; /* 0..256 */
    int h = isqrt(TAG_RADIUS * TAG_RADIUS * 65536 / (65536 + w * w));
    int x = h * w / 256;
    if (x < TAG_SIZE / 2)
        x = TAG_SIZE / 2;
    tag(c, left ? c->width / 2 - x : c->width / 2 + x, baseline - h, text);
}

/* One edge of the lobe, from the listener at (cx, cy) out to the arc. It leans
 * `w` pixels across for 256 up, negative to the left. Positions are in
 * 1/16 px. The edge starts a pixel up. Its round end then stays above the
 * baseline. */
static void edge(const struct rv_canvas *c, int cx, int cy, int w)
{
    int length = isqrt(w * w + 65536);
    rv_canvas_line(c, cx, cy - 16, cx + RADIUS * 16 * w / length,
                   cy - RADIUS * 16 * 256 / length, 2, RV_CANVAS_COLOR_ACCENT);
}

/* The half disc: the lobe washed row by row, the arc and the 45-degree arms
 * over it in the grid colour, then the lobe's edges and rim in the accent.
 * Each edge sits at tan(angle) = that ear's gain from the centre line. The
 * louder ear keeps its edge on the 45-degree Stereo arm. The quieter ear's
 * edge closes towards the centre line and reaches it when that ear is
 * muted. */
static void draw_image(const struct rv_canvas *c, int baseline, int index)
{
    int centre = c->width / 2;
    int left_gain = 32768, right_gain = 32768;
    if (index < BALANCE_CENTRE)
        right_gain = balance_gain((unsigned int)(BALANCE_CENTRE - index));
    else
        left_gain = balance_gain((unsigned int)(index - BALANCE_CENTRE));
    rv_canvas_header(c, rv_text(self, RV_TEXT(stereo_image)), NULL, 0);
    for (int h = 1; h <= RADIUS; h++) {
        int d = isqrt(RADIUS * RADIUS - h * h);
        int l = h * left_gain >> 15, r = h * right_gain >> 15;
        if (l > d)
            l = d;
        if (r > d)
            r = d;
        rv_canvas_rect(c, centre - l, baseline - h, l + r + 1, 1,
                       RV_CANVAS_COLOR_ACCENT_WASH);
    }
    /* The listener sits at the centre of its pixel, in 1/16 px. An arm ends on
     * the arc at 181/256 of the radius across and up. */
    int cx = centre * 16 + 8, cy = baseline * 16 + 8, arm = RADIUS * 16 * 181 / 256;
    rv_canvas_arc(c, cx, cy, RADIUS * 16, 1, 0, -1, 0, 1, RV_CANVAS_COLOR_FILL);
    rv_canvas_line(c, cx, cy, cx - arm, cy - arm, 1, RV_CANVAS_COLOR_FILL);
    rv_canvas_line(c, cx, cy, cx + arm, cy - arm, 1, RV_CANVAS_COLOR_FILL);
    int left_w = left_gain >> TAG_SCALE, right_w = right_gain >> TAG_SCALE;
    edge(c, cx, cy, -left_w);
    edge(c, cx, cy, right_w);
    rv_canvas_arc(c, cx, cy, RADIUS * 16, right_w, -256, -left_w, -256, 2,
                  RV_CANVAS_COLOR_ACCENT);
    rv_canvas_rect(c, centre - RADIUS, baseline, 2 * RADIUS + 1, 1,
                   RV_CANVAS_COLOR_FILL);
    tag_on_arm(c, baseline, left_gain, 1, "L");
    tag_on_arm(c, baseline, right_gain, 0, "R");
}

static void draw_field(const struct rv_canvas *c, int height)
{
    const char *title = rv_text(self, RV_TEXT(balance));
    const char *value = balance_label(self, (uint32_t)position());
    uint8_t state = RV_CELL_STATE_EDITING;
    rv_canvas_fields(c, height - FIELD_HEIGHT, FIELD_HEIGHT, &title, &value, &state, 1);
}

static void draw(const struct rv_context *ctx, int width, int height)
{
    struct rv_canvas c;
    (void)ctx;
    rv_canvas_begin(&c, width, height);
    draw_image(&c, height - FIELD_HEIGHT - FIELD_GAP, position());
    draw_field(&c, height);
}

/* Main republishes from setting_changed, so a change plays at once. */
static void set_position(int next)
{
    if (next != position())
        rv_setting_int_set(self, KEY_BALANCE, next);
}

static int input(const struct rv_context *ctx, const struct rv_input *input)
{
    (void)ctx;
    switch (rv_editor_input(&editor, input)) {
    case RV_EDITOR_EVENT_IGNORED:
        return 0;
    case RV_EDITOR_EVENT_CONSUMED:
        return 1;
    case RV_EDITOR_EVENT_WHEEL:
        set_position(rv_canvas_step(position(), input->delta, BALANCE_STEPS - 1));
        break;
    case RV_EDITOR_EVENT_RESET:
        set_position(BALANCE_CENTRE);
        break;
    default:
        break;
    }
    rv_ui_invalidate(self, NULL);
    return 1;
}

static int prepare(const struct rv_context *ctx)
{
    (void)ctx;
    memset(&editor, 0, sizeof editor);
    editor.depths = DEPTHS;
    return RV_OK;
}

static const struct rv_screen screens[] = {
    RV_SCREEN_CANVAS("editor", RV_TEXT(balance), draw, input,
                     .transition = RV_TRANSITION_FROM_PANE, .prepare = prepare),
};

RV_DESCRIPTOR(module, RV_SCREENS(screens));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
