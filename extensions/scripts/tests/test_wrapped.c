/* SPDX-License-Identifier: GPL-3.0-only */

/* wrapped.c on the host: a character is one unit wide, and rv_hook_next records
 * what Apple's function gets. */

#include "wrapped.h"
#include "osos-2.0.5.h"
#include "rv_api.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

void *bidi_allocate(size_t size)
{
    return malloc(size);
}

void bidi_free(void *block)
{
    free(block);
}

static char got[1024];
static int got_count, draws;
static uint32_t got_align, got_mode;
static int view;

int GraphicsContext_FitWidth(void *context, const char *text, int count, int width,
                             int *out_width)
{
    assert(context && text && !out_width);
    return count < width ? count : width;
}

int GraphicsContext_MeasureUtf8(void *context, const char *text)
{
    int width = 0;
    for (; *text; text++)
        width += ((unsigned char)*text & 0xc0) != 0x80;
    return width;
}

uint32_t(rv_hook_next)(const void *next, uint32_t a, uint32_t b, uint32_t c, uint32_t d,
                       uint32_t e, uint32_t f)
{
    draws++;
    got_count = (int)c;
    got_align = e;
    got_mode = f;
    return 0;
}

/* The test passes the text through a pointer wider than the 32-bit argument. */
#define rv_hook_next(next, a, b, c, d, e, f)                                           \
    (strcpy(got, (const char *)(b)), (rv_hook_next)(next, 0, 0, (uint32_t)(c), d, e, f))
#include "wrapped.c"

static void line(const char *text, int count, int width, uint32_t align,
                 const char *want, int want_count, uint32_t want_align)
{
    wrapped_line(&view, text, count, width, NULL, align, 0, NULL);
    assert(!strncmp(got, want, strlen(want)));
    assert(got_count == want_count && got_align == want_align);
}

static void shorten(const char *text, int width, uint32_t mode, const char *want,
                    uint32_t want_align, uint32_t want_mode)
{
    wrapped_shortened(&view, text, "…", width, NULL, TextAlign_Left, mode);
    assert(!strcmp(got, want) && got_align == want_align && got_mode == want_mode);
    assert(source.graphics == &view);
}

int main(void)
{
    /* Outside wrapped text nothing changes. */
    line("אבג", 3, 9, TextAlign_Left, "אבג", 3, TextAlign_Left);

    /* Each line of a paragraph is reordered on its own and stands right. */
    const char *text = "אב גד\niPod הו\nLatin אב.";
    wrapped_begin(&view, text);
    line(text, 5, 9, TextAlign_Left, "דג בא", 5, TextAlign_Right);
    line(text, 2, 9, TextAlign_Center, "בא", 2, TextAlign_Center);
    /* The second paragraph starts left to right. */
    line(strstr(text, "iPod"), 7, 9, TextAlign_Left, "iPod וה", 7, TextAlign_Left);
    line(strstr(text, "Latin"), 5, 9, TextAlign_Left, "Latin", 5, TextAlign_Left);
    /* A line wider than the view loses its end, not its start. */
    line(text, 5, 2, TextAlign_Left, "בא", 2, TextAlign_Right);
    /* Another context draws as before. */
    int other;
    wrapped_line(&other, text, 2, 9, NULL, TextAlign_Left, 0, NULL);
    assert(!strncmp(got, text, 4) && got_align == TextAlign_Left);

    /* A line that starts with a Latin word keeps its paragraph's direction. */
    text = "אבג iPod דה";
    wrapped_begin(&view, text);
    line(strstr(text, "iPod"), 7, 9, TextAlign_Left, "הד iPod", 7, TextAlign_Right);

    /* So does a line without a right-to-left letter, and its full stop. */
    text = "אבג iPod 20.";
    wrapped_begin(&view, text);
    line(strstr(text, "iPod"), 8, 9, TextAlign_Left, ".iPod 20", 8, TextAlign_Right);
    shorten(strstr(text, "iPod"), 6, TextTruncation_End, "… iPod", TextAlign_Right,
            TextTruncation_None);

    /* Shortened text: the ellipsis ends the line in reading order. */
    shorten("אבגדה", 4, TextTruncation_End, "…גבא", TextAlign_Right, TextTruncation_None);
    shorten("אבגדה", 5, TextTruncation_End, "אבגדה", TextAlign_Left, TextTruncation_End);
    shorten("Latin", 3, TextTruncation_End, "Latin", TextAlign_Left, TextTruncation_End);
    shorten("אבגדה", 4, TextTruncation_Start, "אבגדה", TextAlign_Left,
            TextTruncation_Start);
    /* Text after a line end does not join the line. */
    shorten("אב\nגדהוז", 5, TextTruncation_End, "…בא", TextAlign_Right,
            TextTruncation_None);
    text = "ab אבגד";
    wrapped_begin(&view, text);
    shorten(text, 6, TextTruncation_End, "ab בא…", TextAlign_Left, TextTruncation_None);

    /* A line too long for the buffers is drawn as it is. */
    char longest[1000];
    for (int i = 0; i + 2 < (int)sizeof longest; i += 2)
        memcpy(longest + i, "א", 3);
    wrapped_begin(&view, longest);
    line(longest, 400, 400, TextAlign_Left, longest, 400, TextAlign_Left);
    wrapped_end();
    wrapped_begin(&view, NULL);
    wrapped_end();
    return 0;
}
