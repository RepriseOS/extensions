#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Render the Settings pane icons: Cupertino Icons glyphs fitted into the art
box of 78 x 121 gray coverage masks in the style of the stock Settings icons,
lit from the top and mirrored in a fading reflection below. Drawing uses
ImageMagick's `magick`; the font (CupertinoIcons.ttf from the Flutter
`cupertino_icons` package, MIT, see LICENSE.cupertino-icons) is not in the
repository.

    python3 assets/render.py --font CupertinoIcons.ttf
    python3 assets/render.py --font CupertinoIcons.ttf --check
"""

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "shared"))
from settings_icon import ART_BOTTOM, ART_TOP, glyph, icon, main

# Icon file stem to the glyph's code point in the font and its reach: the
# longer side of the box it is fitted into, centred on the art box.
GLYPHS = {
    "extensions": (0xF61D, 54),  # cube_fill
    "effects": (0xF627, 52),  # dial_fill
    "media": (0xF772, 52),  # play_rectangle_fill
    "system": (0xF8A1, 52),  # wrench_fill
    "other": (0xF648, 52),  # ellipsis_circle_fill
    "libraries": (0xF431, 52),  # lab_flask_solid
}


def renderer(code, reach):
    def render(out, work, font):
        icon(out, work, glyph(work, font, code, reach), ART_TOP, ART_BOTTOM)

    return render


if __name__ == "__main__":
    main(
        __doc__,
        {HERE / f"{stem}.png": renderer(*GLYPHS[stem]) for stem in GLYPHS},
        font=True,
    )
