/* SPDX-License-Identifier: GPL-3.0-only */

#define SB_CONFIG_UNITY
#define malloc bidi_allocate
#define free bidi_free
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#include <SheenBidi/SheenBidi.h>
#include "bidi_lookup.h"
#include "vendor/SheenBidi/Source/BidiChain.c"
#include "vendor/SheenBidi/Source/BracketQueue.c"
#include "vendor/SheenBidi/Source/GeneralCategoryLookup.c"
#include "vendor/SheenBidi/Source/IsolatingRun.c"
#include "vendor/SheenBidi/Source/LevelRun.c"
#include "vendor/SheenBidi/Source/Object.c"
#include "vendor/SheenBidi/Source/RunQueue.c"
#include "vendor/SheenBidi/Source/SBAlgorithm.c"
#include "vendor/SheenBidi/Source/SBBase.c"
#include "vendor/SheenBidi/Source/SBCodepoint.c"
#include "vendor/SheenBidi/Source/SBCodepointSequence.c"
#include "vendor/SheenBidi/Source/SBLine.c"
#include "vendor/SheenBidi/Source/SBLog.c"
#include "vendor/SheenBidi/Source/SBMirrorLocator.c"
#include "vendor/SheenBidi/Source/SBParagraph.c"
#include "vendor/SheenBidi/Source/SBScriptLocator.c"
#include "vendor/SheenBidi/Source/ScriptLookup.c"
#include "vendor/SheenBidi/Source/ScriptStack.c"
#include "vendor/SheenBidi/Source/StatusStack.c"
#pragma GCC diagnostic pop
