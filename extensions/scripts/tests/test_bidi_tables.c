/* SPDX-License-Identifier: GPL-3.0-only */

/* bidi_lookup.h against SheenBidi's own tables, for every codepoint. */
#define SB_CONFIG_UNITY
#include <SheenBidi/SheenBidi.h>

#define LookupBidiType vendor_type
#define LookupMirror vendor_mirror
#define LookupBracketPair vendor_bracket
#include "vendor/SheenBidi/Source/BidiTypeLookup.c"
#include "vendor/SheenBidi/Source/PairingLookup.c"
#undef LookupBidiType
#undef LookupMirror
#undef LookupBracketPair
#undef _SB_INTERNAL_BIDI_TYPE_LOOKUP_H
#undef _SB_INTERNAL_PAIRING_LOOKUP_H
#include "bidi_lookup.h"

#include <assert.h>

int main(void)
{
    for (SBCodepoint cp = 0; cp < 0x110100; cp++) {
        BracketType type, vendor;
        assert(LookupBidiType(cp) == vendor_type(cp));
        assert(LookupMirror(cp) == vendor_mirror(cp));
        assert(LookupBracketPair(cp, &type) == vendor_bracket(cp, &vendor));
        assert(type == vendor);
    }
    return 0;
}
