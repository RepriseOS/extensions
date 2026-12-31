/* SPDX-License-Identifier: GPL-3.0-only */

#include "bidi.h"
#include "script_table.h"

size_t bidi_rtl_length(const char *text, size_t capacity)
{
    if (!text || !capacity)
        return 0;

    size_t length = 0;
    int rtl = 0;
    for (; length < capacity && text[length]; ++length) {
        unsigned lead = (unsigned char)text[length];
        if (rtl || lead < 0xc0)
            continue;
        unsigned width = lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        uint32_t cp = lead & (0x7f >> width);
        unsigned i = 1;
        for (; i < width && length + i < capacity; ++i) {
            unsigned byte = (unsigned char)text[length + i];
            if ((byte & 0xc0) != 0x80)
                break;
            cp = cp << 6 | (byte & 0x3f);
        }
        int script = i == width ? script_of(cp) : -1;
        rtl = cp == 0x200f || (script >= 0 && scripts[script].rtl);
    }
    return rtl && length < capacity ? length : 0;
}
