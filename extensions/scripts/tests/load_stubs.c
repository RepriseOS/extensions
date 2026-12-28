/* SPDX-License-Identifier: GPL-3.0-only */

/* The symbols of main.c's drawing code, which test_load does not enter. */

#include <stdlib.h>

#define UNUSED(name)                                                                   \
    void name(void);                                                                   \
    void name(void)                                                                    \
    {                                                                                  \
        abort();                                                                       \
    }

UNUSED(BitSet_Set)
UNUSED(FontCache_BuildAllGlyphs)
UNUSED(GraphicsContext_GetFontAscent)
UNUSED(GraphicsContext_GetFontDescent)
UNUSED(GraphicsContext_MeasureUtf8)
UNUSED(GraphicsContext_SetDrawMode)
UNUSED(NativeString_AssignUtf8)
UNUSED(SelectedRowTextView_vtable)
UNUSED(SelectionModel_GlyphsReady)
UNUSED(TextView_vtable)
UNUSED(View_BindGraphicsContext)
UNUSED(View_FindViewById)
UNUSED(View_GetLocalContentRect)
UNUSED(emoji_paint)
UNUSED(emoji_prepare)
UNUSED(font_glyphs_index)
UNUSED(font_glyphs_metrics)
UNUSED(font_glyphs_render)
UNUSED(list_forget)
UNUSED(list_observe)
UNUSED(outlines_glyph)
UNUSED(rv_hook_next)
