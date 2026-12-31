/* SPDX-License-Identifier: GPL-3.0-only */
#include "veil.h"
#include "osos-2.0.5.h"
#include "rv_libc.h"

/* The display blends its layers itself, so a sheet with an alpha of its own goes
 * over everything. The menus copy a screen to this layer for some slides and switch
 * it off afterwards; each tick puts the sheet back. */
enum {
    LAYER = 3,
    WIDTH = 320,
    HEIGHT = 240,
    DARK = 0x99,
    TICK_MS = 50,
    RISE_TICKS = 8,  /* until it is that dark */
    SPOKE_TICKS = 2, /* until the next spoke is the bright one */
    CACHE_LINE = 32,
    /* DisplayPipe_order, as Window_AttachToLayer has it: layers 3, 1 and 2, the
     * screen, and the video last. */
    ORDER = 0x0200,
};

#define PIPE(field) RV_FIELD((uint8_t *)DISPLAY_PIPE_BASE, field, volatile uint32_t)
#define SLOT(field)                                                                    \
    PIPE(DisplayPipe_slot0 + LAYER * DisplayPipe_slot_step + DisplaySlot_##field)

/* As TSilverDaisyView has them: six pictures, each in two places, and the shades
 * from the oldest spoke to the newest. */
enum { SPOKES = 12, PICTURES = 6, SIZE = 39 };

static const struct {
    uint8_t x, y;
} places[SPOKES] = {{18, 0},  {22, 1}, {25, 8}, {27, 18}, {25, 22}, {22, 25},
                    {18, 27}, {9, 25}, {2, 22}, {0, 18},  {2, 8},   {9, 1}};

static const uint8_t shades[SPOKES] = {0x5f, 0x5f, 0x5f, 0x5f, 0x5f, 0x5f,
                                       0x5f, 0x7f, 0x9f, 0xbf, 0xdf, 0xff};

/* The text, below the spinner. */
enum {
    TOP = (HEIGHT - SIZE) / 2,
    TEXT_TOP = TOP + SIZE + 11,
    TEXT_HEIGHT = 30,
    BASELINE = 21,
    TEXT_SIZE = 0x3a, /* of RES_Font_BoldSmall, the title bar's */
};

static uint32_t *sheet;
static uint8_t *text_cover; /* behind the sheet, a byte for each pixel of the line */
static struct rv_timer *timer;
static uint32_t age; /* in ticks */
static uint8_t leaving;
static uint32_t order; /* Apple's */

/* The display reads the memory itself, not the processor's cache. */
#ifdef __arm__
RV_ARM static void write_back(const void *start, uint32_t bytes)
{
    uint32_t line = (uint32_t)start & ~(CACHE_LINE - 1), end = (uint32_t)start + bytes;
    for (; line < end; line += CACHE_LINE)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" ::"r"(line) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" ::"r"(0) : "memory");
}
#else
#define write_back(start, bytes) ((void)(start), (void)(bytes))
#endif

static void blend(uint32_t *pixel, uint32_t shade, uint32_t cover, uint32_t dark)
{
    if (!cover)
        return;
    uint32_t alpha = cover + dark * (255 - cover) / 255;
    *pixel = alpha << 24 | shade * cover / alpha * 0x10101;
}

static void draw_spoke(uint32_t which, uint32_t shade, uint32_t dark, uint32_t risen)
{
    const uint8_t *picture = ResourceService_GetBitmap(
        UI_GetResourceService(), RES_BigDaisyPetal0 + which % PICTURES);
    if (!picture || picture[BMap_format] != BMapFormat_Mask4)
        return;
    const int32_t *bounds = (const int32_t *)(picture + BMap_bounds);
    uint32_t height = (uint32_t)(bounds[2] - bounds[0]),
             width = (uint32_t)(bounds[3] - bounds[1]);
    const uint8_t *row = picture + BMap_payload;
    uint32_t *line =
        sheet + (TOP + places[which].y) * WIDTH + (WIDTH - SIZE) / 2 + places[which].x;
    for (; height;
         height--, line += WIDTH, row += RV_FIELD(picture, BMap_stride, uint16_t))
        for (uint32_t x = 0; x < width; x++) {
            uint32_t cover = x & 1 ? row[x / 2] & 15 : row[x / 2] >> 4;
            blend(line + x, shade, cover * 17 * risen / RISE_TICKS, dark);
        }
}

static void draw(void)
{
    uint32_t risen = age < RISE_TICKS ? age : RISE_TICKS,
             dark = DARK * risen / RISE_TICKS;
    int whole = age <= RISE_TICKS;
    uint32_t top = whole ? 0 : TOP, rows = whole ? HEIGHT : SIZE;
    uint32_t *first = sheet + top * WIDTH;
    for (uint32_t i = 0; i < rows * WIDTH; i++)
        first[i] = dark << 24;
    for (uint32_t i = 0; i < SPOKES; i++)
        draw_spoke((age / SPOKE_TICKS + i) % SPOKES, shades[i], dark, risen);
    for (uint32_t i = 0; whole && i < WIDTH * TEXT_HEIGHT; i++)
        blend(sheet + TEXT_TOP * WIDTH + i, 0xff, text_cover[i] * risen / RISE_TICKS,
              dark);
    write_back(first, rows * WIDTH * sizeof *first);
}

static void show_layer(void)
{
    SLOT(stride) = WIDTH * sizeof *sheet;
    SLOT(format) = DisplayFormat_ARGB8888 << 8;
    SLOT(source) = (uint32_t)sheet;
    SLOT(size) = WIDTH << 16 | HEIGHT;
    SLOT(line_words) = WIDTH;
    SLOT(position) = 0;
    if (PIPE(DisplayPipe_order) != ORDER)
        order = PIPE(DisplayPipe_order);
    PIPE(DisplayPipe_order) = ORDER;
    PIPE(DisplayPipe_control) |= DisplayLayerEnable_Layer3;
    DisplayPipe_RequestFrame(DisplayPipe_Get());
}

static void on_tick(void *arg)
{
    (void)arg;
    if (leaving) { /* and the display has read its last picture of it */
        rv_timer_cancel(self, &timer);
        rv_free(self, sheet);
        sheet = NULL;
        leaving = 0;
        return;
    }
    age++;
    draw();
    show_layer();
}

/* Apple's text goes on a white picture of its own, in black; what is missing there is
 * its cover. */
static void write_text(const char *text)
{
    enum { BYTES = WIDTH * TEXT_HEIGHT * 4 };

    memset(text_cover, 0, WIDTH * TEXT_HEIGHT);
    uint32_t font[2];
    Font_Construct(font, "Helvetica", TEXT_SIZE, FontStyle_Bold);
    uint8_t *picture = font[0] ? rv_alloc(self, BMap_payload + BYTES) : NULL;
    if (!picture)
        return;
    memset(picture, 0, BMap_payload);
    RV_FIELD(picture, BMap_format, uint16_t) = BMapFormat_BGRA8888;
    RV_FIELD(picture, BMap_stride, uint16_t) = WIDTH * 4;
    RV_FIELD(picture, BMap_depth, uint16_t) = 32;
    RV_FIELD(picture, BMap_bounds + 8, int32_t) = TEXT_HEIGHT;
    RV_FIELD(picture, BMap_bounds + 12, int32_t) = WIDTH;
    RV_FIELD(picture, BMap_payload_bytes, uint32_t) = BYTES;
    memset(picture + BMap_payload, 0xff, BYTES);

    static const uint8_t black[4] = {0, 0, 0, 0xff};
    uint32_t bitmap[Bitmap_bytes / 4], context[GraphicsContext_bytes / 4];
    Bitmap_Construct(bitmap);
    GraphicsContext_InitFromBitmapResource(context, bitmap, picture);
    GraphicsContext_SetFont(context, font);
    GraphicsContext_SetColor(context, black);
    GraphicsContext_SetDrawMode(context, GraphicsDrawMode_Text);
    int left = (WIDTH - GraphicsContext_MeasureUtf8(context, text)) / 2;
    GraphicsContext_SetTextPen(context, left > 0 ? left : 0, BASELINE);
    GraphicsContext_DrawUtf8(context, text);
    GraphicsContext_Destroy(context);
    Bitmap_Destroy(bitmap);

    for (uint32_t i = 0; i < WIDTH * TEXT_HEIGHT; i++)
        text_cover[i] = 0xff - picture[BMap_payload + 4 * i];
    rv_free(self, picture);
}

void veil_show(const char *text)
{
    leaving = 0;
    if (sheet)
        return;
    sheet = rv_alloc(self, WIDTH * HEIGHT * sizeof *sheet + WIDTH * TEXT_HEIGHT);
    if (!sheet)
        return;
    text_cover = (uint8_t *)(sheet + WIDTH * HEIGHT);
    if (text)
        write_text(text);
    else
        memset(text_cover, 0, WIDTH * TEXT_HEIGHT);
    age = 0;
    order = ORDER;
    timer = rv_timer_start(self, TICK_MS, 1, on_tick, NULL);
    if (!timer) {
        rv_free(self, sheet);
        sheet = NULL;
    }
}

void veil_hide(void)
{
    if (!sheet || leaving)
        return;
    leaving = 1;
    if (PIPE(DisplayPipe_order) == ORDER)
        PIPE(DisplayPipe_order) = order;
    if (SLOT(source) == (uint32_t)sheet) /* or a slide has the layer */
        PIPE(DisplayPipe_control) &= ~(uint32_t)DisplayLayerEnable_Layer3;
    DisplayPipe_RequestFrame(DisplayPipe_Get());
}
