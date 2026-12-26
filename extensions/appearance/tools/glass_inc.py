#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write glass_defaults.inc, the glass that the setting On gives light and dark: the
values a theme gets that only turns the elements on. The selection bar is not in it.

    python3 tools/glass_inc.py build/glass_defaults.inc
"""

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "themes"))
from rvt import glass  # noqa: E402

lines = ["static const uint8_t glass_defaults[2][RVT_GLASS_BYTES] = {"]
for appearance in ("light", "dark"):
    panes = {element: glass.DEFAULTS[appearance][element] for element in glass.PANES}
    data = glass.encode(panes)
    lines.append(f"    {{{', '.join(str(byte) for byte in data)}}},")
lines.append("};")
Path(sys.argv[1]).write_text("\n".join(lines) + "\n")
