#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Render the Settings pane icon: the Cupertino Icons arrow_up_arrow_down
glyph fitted into the art box of the stock Settings icons on a 78 x 121 gray
coverage mask, lit from the top and mirrored in a fading reflection below.
Drawing uses ImageMagick's `magick`; the font (CupertinoIcons.ttf from the
Flutter `cupertino_icons` package, MIT, see LICENSE.cupertino-icons) is not in
the repository.

    python3 assets/render.py --font CupertinoIcons.ttf
    python3 assets/render.py --font CupertinoIcons.ttf --check
"""

import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "shared"))
from settings_icon import ART_BOTTOM, ART_TOP, glyph, icon, main

ARROW_UP_ARROW_DOWN, REACH = 0xF51F, 52


def render(out, work, font):
    icon(out, work, glyph(work, font, ARROW_UP_ARROW_DOWN, REACH), ART_TOP, ART_BOTTOM)


if __name__ == "__main__":
    main(__doc__, {HERE / "settings-sorting.png": render}, font=True)
