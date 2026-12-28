#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the tests of the player for .pbg games: python3 tests/run.py EAPP_SDK."""

import subprocess
import sys
import tempfile
from pathlib import Path

arcade = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(arcade / "text"))
import table  # noqa: E402

font = arcade / "engine/games/arcade/core_textfont.h"
characters = table.font_characters(font.read_text())
english = {"some": "%d of %d", "word": "Word"}
for words, count in (
    ({"word": "Größe"}, 0),
    ({"some": "%d von %d"}, 0),
    ({"other": "Wort"}, 1),
    ({"word": ""}, 1),
    ({"some": "%d"}, 1),
    ({"some": "%s of %d"}, 1),
    ({"word": "言葉"}, 1),
):
    found = table.problems(words, english, characters)
    assert len(found) == count, (words, found)

sdk = Path(sys.argv[1]).resolve()
if not (sdk / "eapp.h").is_file():
    sys.exit(f"{sdk} is no checkout of RepriseOS/eapp-sdk")
files = sorted((arcade / "text").glob("*.toml"), key=lambda p: (p.stem != "en", p.stem))
with tempfile.TemporaryDirectory(prefix="arcade-tests-") as name:
    out = Path(name)
    subprocess.run(
        [sys.executable, str(arcade / "text/table.py"), str(font), str(out / "words.h")]
        + [str(p) for p in files],
        check=True,
    )
    subprocess.run(
        ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g"]
        + ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
        + [f"-I{p}" for p in (out, sdk, arcade, arcade / "player", arcade / "engine")]
        + [str(arcade / "tests/contracts.c"), str(arcade / "font.c")]
        + [str(arcade / "../../shared/cover_color.c"), "-o", str(out / "contracts")],
        check=True,
    )
    subprocess.run([str(out / "contracts")], check=True)
    subprocess.run(
        ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-g"]
        + ["-fsanitize=address,undefined", "-fno-sanitize-recover=undefined"]
        + [f"-I{arcade}", str(arcade / "tests/wheel.c"), "-o", str(out / "wheel")],
        check=True,
    )
    subprocess.run([str(out / "wheel")], check=True)
print("Arcade contracts passed")
