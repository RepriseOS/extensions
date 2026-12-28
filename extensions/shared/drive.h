/* SPDX-License-Identifier: GPL-3.0-only */

/* Whether a module may load when it is first wanted. On a flash disk that takes a few
 * milliseconds. A hard disk that sleeps has to spin up first, so there a module that a
 * setting alone can ask for loads with the extension.
 *
 * The order of the checks follows the core's rvx_storage_is_flash (storage.c). */

#ifndef DRIVE_H
#define DRIVE_H
#include "osos-2.0.5.h"
#include <stdint.h>

/* Byte `i` of the model name: words hold two characters, the first in the high byte. */
static char drive_model(unsigned i)
{
    enum { MODEL = 27, MODEL_BYTES = 40 };

    return i < MODEL_BYTES ? (char)(ATA_Identify[MODEL + i / 2] >> (i % 2 ? 0 : 8)) : 0;
}

/* 0 for a hard disk and for anything that may be one. */
static int drive_is_flash(void)
{
    enum { ROTATION_RATE = 217, SLOWEST = 0x0401, FASTEST = 0xfffe };

    static const char makers[][8] = {"TOSHIBA", "SAMSUNG"};
    unsigned rate = ATA_Identify[ROTATION_RATE], named = 0;
    if (rate == 0x0001 || rate == 0x0100) /* some adapters swap the bytes */
        return 1;
    if (rate >= SLOWEST && rate <= FASTEST)
        return 0;
    for (unsigned i = 0; drive_model(i); i++) {
        char a = drive_model(i), b = drive_model(i + 1), c = drive_model(i + 2);
        int starts = !i || drive_model(i - 1) == ' ';
        named |= a != ' ';
        /* Apple's drives: Toshiba MK1634GAL, Samsung HS12YHA and the like. */
        if (starts && ((a == 'M' && b == 'K') || (a == 'H' && b == 'S')) && c >= '0' &&
            c <= '9')
            return 0;
        for (unsigned m = 0; m < 2; m++) {
            unsigned n = 0;
            while (makers[m][n] && drive_model(i + n) == makers[m][n])
                n++;
            if (!makers[m][n])
                return 0;
        }
    }
    return named != 0;
}

#endif
