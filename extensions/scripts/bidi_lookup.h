/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

/* SheenBidi's LookupBidiType, LookupMirror and LookupBracketPair on the tables
 * of bidi_tables.inc. bidi_vendor.c compiles this in place of
 * BidiTypeLookup.c and PairingLookup.c. */

#include "bidi_tables.inc"
#include "vendor/SheenBidi/Source/BidiTypeLookup.h"
#include "vendor/SheenBidi/Source/BracketType.h"
#include "vendor/SheenBidi/Source/PairingLookup.h"

SB_INTERNAL SBBidiType LookupBidiType(SBCodepoint cp)
{
    if (cp < 0x20000)
        return type_data[type_blocks[type_rows[cp >> 7] * 16 + (cp >> 3 & 15)] * 8 +
                         (cp & 7)];
    if (cp > 0x10ffff)
        return SBBidiTypeON;
    if (cp >= 0xe0100 && cp <= 0xe01ef)
        return SBBidiTypeNSM;
    if (cp >> 12 == 0xe0 || (cp & 0xffff) >= 0xfffe)
        return SBBidiTypeBN;
    return SBBidiTypeL;
}

/* An index into pair_differences with the bracket type in its high bits. */
static unsigned pair_of(SBCodepoint cp)
{
    if (cp > 0xffff)
        return 0;
    return pair_data[pair_blocks[pair_rows[cp >> 8] * 32 + (cp >> 3 & 31)] * 8 +
                     (cp & 7)];
}

SB_INTERNAL SBCodepoint LookupMirror(SBCodepoint cp)
{
    const int difference = pair_differences[pair_of(cp) & BracketTypeInverseMask];
    return difference ? cp + difference : 0;
}

SB_INTERNAL SBCodepoint LookupBracketPair(SBCodepoint cp, BracketType *type)
{
    const unsigned pair = pair_of(cp);
    *type = pair & BracketTypePrimaryMask;
    return *type ? cp + pair_differences[pair & BracketTypeInverseMask] : 0;
}
