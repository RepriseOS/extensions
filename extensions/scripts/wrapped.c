/* SPDX-License-Identifier: GPL-3.0-only */

#include "wrapped.h"
#include "bidi.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include "rv_libc.h"

enum {
    LINE_BYTES = 384, /* over 120 characters of three bytes */
    BASE_BYTES = 3,   /* the direction mark in front of a line */
    PARAGRAPH_BYTES = 768
};

static struct {
    void *graphics; /* NULL while no wrapped text is drawn */
    const char *text;
    uint32_t bytes;
} source;

void wrapped_begin(void *graphics, const char *text)
{
    source.graphics = graphics;
    source.text = text;
    source.bytes = text ? (uint32_t)strlen(text) : 0;
}

void wrapped_end(void)
{
    source.graphics = NULL;
}

/* The bytes of the first `count` characters, up to the NUL. */
static uint32_t bytes_of(const char *text, int count)
{
    uint32_t bytes = 0;
    while (text[bytes]) {
        if (((uint8_t)text[bytes] & 0xc0) != 0x80 && count-- <= 0)
            break;
        bytes++;
    }
    return bytes;
}

static int characters_of(const char *text)
{
    int count = 0;
    for (; *text; text++)
        count += ((uint8_t)*text & 0xc0) != 0x80;
    return count;
}

/* Whether the paragraph `line` belongs to starts right to left. A line can
 * start with a word of the other direction. */
static int starts_rtl(const char *line)
{
    if ((uintptr_t)line - (uintptr_t)source.text <= source.bytes)
        while (line > source.text && line[-1] != '\n' && line[-1] != '\r')
            line--;
    return bidi_starts_rtl(line, PARAGRAPH_BYTES);
}

/* `bytes` of `text` in visual order in `out`, which holds LINE_BYTES. 0 when the
 * stored order is the visual one. */
static int reorder(const char *text, uint32_t bytes, int rtl, char *out)
{
    char line[LINE_BYTES];
    if (bytes >= sizeof line - BASE_BYTES)
        return 0;
    /* U+200F or U+200E gives the line the direction of its paragraph.
     * bidi_visual leaves it out of the result. */
    memcpy(line, rtl ? "\xe2\x80\x8f" : "\xe2\x80\x8e", BASE_BYTES);
    memcpy(line + BASE_BYTES, text, bytes);
    line[BASE_BYTES + bytes] = 0;
    return bidi_visual(line, out, LINE_BYTES) == out;
}

static uint32_t side(uint32_t align, int rtl)
{
    return rtl && align == TextAlign_Left ? TextAlign_Right : align;
}

/* The core hands `layout` on: rv_hook_next takes six arguments. */
int wrapped_line(void *context, const char *text, int count, int width,
                 const void *next, uint32_t align, uint32_t unused, void *layout)
{
    (void)layout;
    char visual[LINE_BYTES];
    if (source.graphics && context == source.graphics) {
        /* A line can be wider than the view. Its end is what does not show. */
        int kept = GraphicsContext_FitWidth(context, text, count, width, NULL);
        int rtl = starts_rtl(text);
        if (reorder(text, bytes_of(text, kept), rtl, visual)) {
            text = visual;
            count = characters_of(visual);
            align = side(align, rtl);
        }
    }
    return (int)rv_hook_next(next, (uintptr_t)context, (uintptr_t)text, (uint32_t)count,
                             (uint32_t)width, align, unused);
}

/* The last line of a view that shortens its text comes with all the text that
 * is left. */
int wrapped_shortened(void *context, const char *text, const char *ellipsis, int width,
                      const void *next, uint32_t align, uint32_t mode)
{
    char visual[LINE_BYTES + 8];
    uint32_t dots = ellipsis ? (uint32_t)strlen(ellipsis) : 0;
    int shortened = 0;
    if (source.graphics && context == source.graphics && mode == TextTruncation_End &&
        dots && dots <= sizeof visual - LINE_BYTES) {
        int count = characters_of(text);
        if (GraphicsContext_FitWidth(context, text, count, width, NULL) < count) {
            int room = width - GraphicsContext_MeasureUtf8(context, ellipsis);
            int kept = GraphicsContext_FitWidth(context, text, count, room, NULL);
            uint32_t bytes = bytes_of(text, kept), line = 0;
            while (line < bytes && text[line] != '\n' && text[line] != '\r')
                line++;
            int rtl = starts_rtl(text);
            /* The ellipsis stands where the reader reaches the end of the line. */
            char *at = visual + (rtl ? dots : 0);
            if (reorder(text, line, rtl, at)) {
                memcpy(rtl ? visual : at + strlen(at), ellipsis, dots + !rtl);
                text = visual;
                align = side(align, rtl);
                mode = TextTruncation_None;
                shortened = 1;
            }
        }
    }
    /* Text_DrawLine draws the finished line. */
    void *graphics = source.graphics;
    if (shortened)
        source.graphics = NULL;
    int drawn = (int)rv_hook_next(next, (uintptr_t)context, (uintptr_t)text,
                                  (uintptr_t)ellipsis, (uint32_t)width, align, mode);
    source.graphics = graphics;
    return drawn;
}
