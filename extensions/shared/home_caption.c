/* SPDX-License-Identifier: GPL-3.0-only */
#include "home_caption.h"
#include "osos-2.0.5.h"
#include "rv_firmware.h"
#include "rv_libc.h"

/* The OS has 0x4d there, which fills the pane. This size is in the firmware as well. */
enum { CAPTION_SIZE = 0x3f };

extern rv_extension_handle self;

/* All the panes of the home screen share the view, so the text tells ours. */
static int is_ours(const rv_text_id *captions, uint32_t count, const void *view,
                   const char *text)
{
    if (!text || rv_ui_stock_view(RV_FIELD(view, View_id, uint32_t)) !=
                     RES_MediaMenuPreview_Caption_Text)
        return 0;
    for (uint32_t i = 0; i < count; i++)
        if (!strcmp(text, rv_text(self, captions[i])))
            return 1;
    return 0;
}

uint32_t home_caption_draw(const rv_text_id *captions, uint32_t count, void *view,
                           const char *text, void *argument, const void *next)
{
    uint8_t *context = (uint8_t *)view + TextView_context;
    uint32_t smaller[2] = {0, 0}, usual[2];
    if (is_ours(captions, count, view, text))
        Font_Construct(smaller, "Helvetica", CAPTION_SIZE, FontStyle_Bold);
    if (smaller[0]) {
        usual[0] = RV_FIELD(context, GraphicsContext_font, uint32_t);
        usual[1] = RV_FIELD(context, GraphicsContext_font + 4, uint32_t);
        GraphicsContext_SetFont(context, smaller);
        /* The view may have measured it before, in the usual font: its scroll timer does,
         * and so does the return to the home screen. */
        if (RV_FIELD(view, MarqueeTextView_text_width, int32_t) !=
            GraphicsContext_MeasureUtf8(context, text) +
                RV_FIELD(view, MarqueeTextView_padding, int32_t))
            RV_FIELD(view, MarqueeTextView_measured_for, int32_t) = -1;
    }
    uint32_t result =
        rv_hook_next(next, (uint32_t)view, (uint32_t)text, (uint32_t)argument, 0, 0, 0);
    if (smaller[0])
        GraphicsContext_SetFont(context, usual);
    return result;
}
