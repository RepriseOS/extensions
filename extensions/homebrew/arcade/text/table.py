#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Write the C table of the menus' words: table.py FONT.h OUT.h en.toml FILE.toml...

A file is named after its language (de.toml) or its locale (de_CH.toml). A key
that English lacks, other % fields than the English text has or a character the
font lacks stops the build."""

import json
import re
import sys
import tomllib
from pathlib import Path

FIELD = re.compile(r"%[^a-zA-Z%]*[a-zA-Z%]")


def font_characters(header: str) -> set[int]:
    table = re.search(r"textfont_cp\[.*?\] = \{(.*?)\}", header, re.S)
    if not table:
        sys.exit("the font header has no textfont_cp")
    return {int(code, 16) for code in re.findall(r"0x[0-9a-f]+", table[1])}


def problems(words: dict, english: dict, font: set[int]) -> list[str]:
    found = []
    for key, text in words.items():
        if key not in english:
            found.append(f"{key} is no key of en.toml")
            continue
        if not isinstance(text, str) or not text:
            found.append(f"{key} has no text")
            continue
        if FIELD.findall(text) != FIELD.findall(english[key]):
            found.append(f"{key} needs the fields of {english[key]!r} in that order")
        missing = sorted({c for c in text if ord(c) not in font})
        if missing:
            found.append(f"{key} uses {' '.join(missing)}, which the font lacks")
    return found


def table(files: list[tuple[str, dict]]) -> str:
    keys = list(files[0][1])
    lines = ["/* Made by text/table.py. */", "#pragma once", "", "enum word {"]
    lines += [f"    WORD_{key.upper()}," for key in keys]
    lines += ["    WORDS", "};", "", "#ifdef WORD_TABLE"]
    lines += ["static const struct {", "    const char *locale;"]
    lines += ["    const char *words[WORDS];", "} languages[] = {"]
    for locale, words in files:
        lines.append(f'    {{"{locale}", {{')
        for key in keys:
            if key in words:
                text = json.dumps(words[key], ensure_ascii=False)
                lines.append(f"        [WORD_{key.upper()}] = {text},")
        lines.append("    }},")
    return "\n".join(lines + ["};", "#endif", ""])


def main() -> None:
    font = font_characters(Path(sys.argv[1]).read_text())
    files = [(Path(p).stem, tomllib.loads(Path(p).read_text())) for p in sys.argv[3:]]
    if not files or files[0][0] != "en":
        sys.exit("en.toml comes first")
    errors = [
        f"{locale}.toml: {problem}"
        for locale, words in files
        for problem in problems(words, files[0][1], font)
    ]
    if errors:
        sys.exit("\n".join(errors))
    Path(sys.argv[2]).write_text(table(files))


if __name__ == "__main__":
    main()
