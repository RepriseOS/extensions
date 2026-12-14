# Scripts

Draws the scripts Apple's fonts lack in Apple's menus, song lists, Cover Flow, Now Playing and File Info. A new script is added here, as [Adding a script](#adding-a-script) describes.

Scripts draws Hebrew. Its letters and points come from Noto Sans Hebrew. Bold text uses its SemiBold weight.

Hebrew reads right to left. A line that mixes Hebrew with Latin text or numbers follows the Unicode bidirectional algorithm. A title that starts in Hebrew and runs too long is cut at its end, on the left. Its marquee scrolls from the right.

The Languages extension shows a language whose file names a script, such as Hebrew's `script = "Hebr"`, while Scripts draws that script.

| | |
|---|---|
| Default | on |
| Memory | image; a script's glyphs (8 KB for Hebrew) from the first time its text shows until reboot, and its characters in Apple's glyph cache |
| Settings | none |

## Adding a script

A script is a row of `scripts[]` in `script_table.c` and a glyph pack:

1. List the script's characters under its lowercase code in `REPERTOIRES` of `tools/make_glyphs.py`.
2. Draw the glyphs: `tools/make_glyphs.py FONT glyphs/<code>.inc --script <code>`, and again with `--weight 600` for `glyphs/<code>-bold.inc`. The font's licence goes in `assets/` and `NOTICE`.
3. Add the pack to the `Makefile` and to `manifest.toml` as an `[[asset]]` named `glyphs-<code>`.
4. Add the row and raise `SCRIPT_COUNT` in `script_table.h`. A row holds the ISO 15924 code, the codepoint range, the first glyph index past the last script's regular and bold glyphs, whether it reads right to left, and the asset name.
5. A language in the script names its code in its [Languages](../languages/README.md#rules) file: `script = "Hebr"`.

Run `make check SDK=<sdk>` from the repository root for the host tests.
