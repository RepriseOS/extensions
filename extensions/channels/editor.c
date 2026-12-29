/* SPDX-License-Identifier: GPL-3.0-only */

/* The Channels screen: the stereo image as a half disc, Left and Right at
 * its arms, with a lobe as wide as the chosen mode and width leave it. The
 * wheel picks Mode or, in Custom, Width. Select edits it, holding Select puts
 * it back to its default and Menu steps back out. Every change plays at once. */

#include "labels.h"
#include "rv_canvas.h"
#include "rv_libc.h"
#include "rv_ui.h"
#include "shared.h"

rv_extension_handle self;

enum { DEPTH_PARAMETER, DEPTH_EDIT, DEPTHS };

static const rv_text_id title_ids[PARAM_COUNT] = {RV_TEXT_STOCK(mode), RV_TEXT(width)};
static const uint8_t keys[PARAM_COUNT] = {KEY_MODE, KEY_WIDTH};
static const uint8_t counts[PARAM_COUNT] = {CHANNELS_MODES, WIDTH_LABELS};
static const uint8_t defaults[PARAM_COUNT] = {MODE_DEFAULT, WIDTH_DEFAULT};

enum {
    CENTRE_Y = 154, /* the listener; the baseline of the half disc */
    RADIUS = 110,
    TAG_RADIUS = RADIUS + 14, /* the L and R tags sit just outside the arc */
    TAG_SIZE = 18,
    CELL_TOP = 169, /* the cells run to the bottom of the canvas */
};

static struct {
    struct rv_editor input;
    int parameter;
} editor;

static int value(int parameter)
{
    return rv_clamp(rv_setting_int_get(self, keys[parameter]), 0,
                    counts[parameter] - 1);
}

static int isqrt(int n)
{
    int r = 0;
    while ((r + 1) * (r + 1) <= n)
        r++;
    return r;
}

/* The image the mode draws: a lobe of this width in percent, or none, and the
 * channel each arm of it plays. Mono, Left Only and Right Only are a width of
 * 0; Karaoke is pure side, drawn along the baseline instead. */
struct image {
    int lobe;                         /* a lobe is drawn */
    int width;                        /* percent */
    int baseline;                     /* Karaoke's line along the baseline */
    const char *left_tag, *right_tag; /* at the lobe's arms, NULL for none */
    const char *top_tag;              /* above a centre line, NULL for none */
};

static struct image image_of(int mode, int width_index)
{
    struct image image = {.lobe = 1, .width = 100, .left_tag = "L", .right_tag = "R"};
    switch (mode) {
    case CHANNELS_MONO:
        image.width = 0;
        image.left_tag = image.right_tag = NULL;
        break;
    case CHANNELS_LEFT:
    case CHANNELS_RIGHT:
        image.width = 0;
        image.left_tag = image.right_tag = NULL;
        image.top_tag = mode == CHANNELS_LEFT ? "L" : "R";
        break;
    case CHANNELS_KARAOKE:
        image.lobe = 0;
        image.baseline = 1;
        image.left_tag = image.right_tag = NULL;
        break;
    case CHANNELS_SWAP:
        image.left_tag = "R";
        image.right_tag = "L";
        break;
    case CHANNELS_CUSTOM:
        image.width = (int)width_percent(width_index);
        break;
    default:
        break;
    }
    return image;
}

/* A tag centred on (x, y). */
static void tag(const struct rv_canvas *c, int x, int y, const char *text)
{
    rv_canvas_text(c, x - TAG_SIZE / 2, y - TAG_SIZE / 2, TAG_SIZE, TAG_SIZE, text, 0,
                   RV_ALIGN_CENTER, RV_CANVAS_COLOR_ACCENT);
}

/* One edge of the lobe, from the listener at (cx, cy) out to the arc. It leans
 * `w` pixels across for 100 up, negative to the left. Positions are in
 * 1/16 px. The edge starts a pixel up. Its round end then stays above the
 * baseline. */
static void edge(const struct rv_canvas *c, int cx, int cy, int w)
{
    int length = isqrt(w * w + 10000);
    rv_canvas_line(c, cx, cy - 16, cx + RADIUS * 16 * w / length,
                   cy - RADIUS * 16 * 100 / length, 2, RV_CANVAS_COLOR_ACCENT);
}

/* The half disc: the lobe washed row by row, the arc and the 45-degree arms of
 * the Stereo frame over it in the grid colour, then the lobe's edges and rim
 * in the accent. A hard-panned source sits on an edge. The edge lies at
 * tan(angle) = width / 100 from the centre line, held inside the arc. */
static void draw_image(const struct rv_canvas *c, const struct image *image)
{
    int centre = c->width / 2;
    rv_canvas_header(c, rv_text(self, RV_TEXT(stereo_image)), NULL, 0);
    if (image->lobe) {
        for (int h = 1; h <= RADIUS; h++) {
            int d = isqrt(RADIUS * RADIUS - h * h);
            int e = h * image->width / 100;
            if (e > d)
                e = d;
            rv_canvas_rect(c, centre - e, CENTRE_Y - h, 2 * e + 1, 1,
                           RV_CANVAS_COLOR_ACCENT_WASH);
        }
    }
    /* The listener sits at the centre of its pixel, in 1/16 px. An arm ends on
     * the arc at 181/256 of the radius across and up. */
    int cx = centre * 16 + 8, cy = CENTRE_Y * 16 + 8, arm = RADIUS * 16 * 181 / 256;
    rv_canvas_arc(c, cx, cy, RADIUS * 16, 1, 0, -1, 0, 1, RV_CANVAS_COLOR_FILL);
    rv_canvas_line(c, cx, cy, cx - arm, cy - arm, 1, RV_CANVAS_COLOR_FILL);
    rv_canvas_line(c, cx, cy, cx + arm, cy - arm, 1, RV_CANVAS_COLOR_FILL);
    if (image->lobe) {
        int w = image->width;
        edge(c, cx, cy, w);
        /* At 0 % both edges are the centre line, with no rim between. */
        if (w) {
            edge(c, cx, cy, -w);
            rv_canvas_arc(c, cx, cy, RADIUS * 16, w, -100, -w, -100, 2,
                          RV_CANVAS_COLOR_ACCENT);
        }
    }
    rv_canvas_rect(c, centre - RADIUS, CENTRE_Y, 2 * RADIUS + 1, 1,
                   RV_CANVAS_COLOR_FILL);
    if (image->baseline)
        rv_canvas_rect(c, centre - RADIUS, CENTRE_Y - 1, 2 * RADIUS + 1, 2,
                       RV_CANVAS_COLOR_ACCENT);

    /* The arm tags follow the lobe's edge out past the arc; at 0 % they would
     * meet, so they keep a little apart. */
    if (image->left_tag) {
        int w = image->width;
        int h = isqrt(TAG_RADIUS * TAG_RADIUS * 10000 / (10000 + w * w));
        int x = h * w / 100;
        if (x < TAG_SIZE / 2)
            x = TAG_SIZE / 2;
        tag(c, centre - x, CENTRE_Y - h, image->left_tag);
        tag(c, centre + x, CENTRE_Y - h, image->right_tag);
    }
    if (image->top_tag)
        tag(c, centre, CENTRE_Y - TAG_RADIUS, image->top_tag);
}

/* Outside Custom the Width cell reads inactive and shows the width the mode
 * plays. Swap mirrors the sides and plays -100 %. Karaoke plays only the side
 * signal and shows a hyphen. Custom shows the stored width. */
static void draw_parameters(const struct rv_canvas *c, int mode,
                            const struct image *image)
{
    char text[PARAM_COUNT][LABEL_BYTES];
    const char *values[PARAM_COUNT];
    uint8_t states[PARAM_COUNT];
    for (int parameter = 0; parameter < PARAM_COUNT; parameter++) {
        values[parameter] =
            channels_label(parameter, value(parameter), text[parameter]);
        states[parameter] = parameter != editor.parameter      ? RV_CELL_STATE_IDLE
                            : editor.input.depth == DEPTH_EDIT ? RV_CELL_STATE_EDITING
                                                               : RV_CELL_STATE_SELECTED;
    }
    if (mode != CHANNELS_CUSTOM) {
        values[PARAM_WIDTH] = "-";
        if (mode == CHANNELS_SWAP) {
            values[PARAM_WIDTH] = "-100 %";
        } else if (image->lobe) {
            rv_format_int(text[PARAM_WIDTH], LABEL_BYTES, image->width, " %");
            values[PARAM_WIDTH] = text[PARAM_WIDTH];
        }
        states[PARAM_WIDTH] |= RV_CELL_STATE_MUTED;
    }
    const char *titles[PARAM_COUNT];
    for (int i = 0; i < PARAM_COUNT; i++)
        titles[i] = rv_text(self, title_ids[i]);
    rv_canvas_cells(c, CELL_TOP, c->height - CELL_TOP, titles, values, states,
                    PARAM_COUNT);
}

static void draw(const struct rv_context *ctx, int width, int height)
{
    struct rv_canvas c;
    (void)ctx;
    rv_canvas_begin(&c, width, height);
    int mode = value(PARAM_MODE);
    struct image image = image_of(mode, value(PARAM_WIDTH));
    draw_image(&c, &image);
    draw_parameters(&c, mode, &image);
}

static void wheel(int delta)
{
    if (editor.input.depth == DEPTH_PARAMETER) {
        /* Width plays only in Custom. The wheel stops at Mode in the other modes. */
        int last = value(PARAM_MODE) == CHANNELS_CUSTOM ? PARAM_COUNT - 1 : PARAM_MODE;
        editor.parameter = rv_canvas_step(editor.parameter, delta, last);
        return;
    }
    int previous = value(editor.parameter);
    int next = rv_canvas_step(previous, delta, counts[editor.parameter] - 1);
    if (next == previous)
        return;
    /* Main republishes from setting_changed, so the change plays at once. */
    rv_setting_int_set(self, keys[editor.parameter], next);
}

/* A held Select puts the highlighted value back to its default. */
static void reset(void)
{
    if (value(editor.parameter) == defaults[editor.parameter])
        return;
    /* Main republishes from setting_changed, so the change plays at once. */
    rv_setting_int_set(self, keys[editor.parameter], defaults[editor.parameter]);
}

static int input(const struct rv_context *ctx, const struct rv_input *input)
{
    (void)ctx;
    switch (rv_editor_input(&editor.input, input)) {
    case RV_EDITOR_EVENT_IGNORED:
        return 0;
    case RV_EDITOR_EVENT_CONSUMED:
        return 1;
    case RV_EDITOR_EVENT_WHEEL:
        wheel(input->delta);
        break;
    case RV_EDITOR_EVENT_RESET:
        reset();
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
    editor.input.depths = DEPTHS;
    return RV_OK;
}

static const struct rv_screen screens[] = {
    RV_SCREEN_CANVAS("editor", RV_TEXT(channels), draw, input,
                     .transition = RV_TRANSITION_FROM_PANE, .prepare = prepare),
};

RV_DESCRIPTOR(module, RV_SCREENS(screens));

const struct rv_descriptor *rv_module_entry(rv_extension_handle handle)
{
    self = handle;
    return &module;
}
