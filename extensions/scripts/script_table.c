/* SPDX-License-Identifier: GPL-3.0-only */

#include "script_table.h"

/* Apple 2.0.5 uses 16-bit glyph indices. Its four scalable faces end below
 * 0x4300. */
const struct script scripts[SCRIPT_COUNT] = {
    {{'H', 'e', 'b', 'r'}, 0x0590, 0x05ff, 0x6000, 1, "outlines-hebr"},
};

int script_of(uint32_t codepoint)
{
    for (int i = 0; i < SCRIPT_COUNT; i++)
        if (codepoint >= scripts[i].first && codepoint <= scripts[i].last)
            return i;
    return -1;
}

int script_named(const char *code)
{
    for (int i = 0; i < SCRIPT_COUNT; i++) {
        const char *c = scripts[i].code;
        if (code[0] == c[0] && code[1] == c[1] && code[2] == c[2] && code[3] == c[3] &&
            !code[4])
            return i;
    }
    return -1;
}
