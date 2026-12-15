# Scripts

Draws the scripts Apple's fonts lack in Apple's menus, song lists, Cover Flow, Now Playing and File Info. A new script is added here, as [Adding a script](#adding-a-script) describes.

Scripts draws Hebrew. Apple's FreeType rasterizer draws Noto Sans Hebrew Regular outlines at each font's requested size. Scripts thickens the same outlines for bold text.

Hebrew reads right to left. A line that mixes Hebrew with Latin text or numbers follows the Unicode bidirectional algorithm. A title that starts in Hebrew and runs too long is cut at its end, on the left. Static rows show the ellipsis on the left. A scrolling title starts at the right edge, fades on the left and moves right to show the rest. Cover Flow keeps centered captions.

The Languages extension shows a language whose file names a script, such as Hebrew's `script = "Hebr"`, while Scripts draws that script.

| | |
|---|---|
| Default | on |
| Memory | 32,076 bytes for the module image. Once Hebrew is selected or displayed, 4,871 bytes for outlines and up to 784 bytes for reordered labels, excluding allocator overhead. Apple's glyph cache grows with the characters shown. |
| Settings | none |

The label cache keeps up to three reordered strings of at most 127 bytes each, alongside their original text. Scripts adds only characters it has seen and keeps the outlines until reboot.

## Adding a script

Setting the RTL flag enables bidirectional ordering and the shared label cache. Lines whose first strong character is RTL also use left-side truncation and the mirrored marquee fade. Scripts that change letter forms based on their neighbors need separate shaping support.

1. List the script's characters under its lowercase code in `REPERTOIRES` in `tools/make_outlines.py`.
2. With fontTools installed, run `python3 tools/make_outlines.py FONT glyphs/<code>.outlines --script <code>` from this directory. Hebrew uses Noto Sans Hebrew Regular 3.001. Record the font in `NOTICE` and include its licence in `assets/`.
3. Add the file to `manifest.toml` as an `[[asset]]` named `outlines-<code>` with `preload = "never"` and `compress = false`.
4. Add a row to `scripts[]` in `script_table.c` with the ISO 15924 code, inclusive codepoint range, first unused glyph index, right-to-left flag and asset name. Reserve one index per codepoint in the range. Raise `SCRIPT_COUNT` and ensure `SCRIPT_MAX_SPAN` covers the widest range rounded up to a multiple of eight.
5. Set the script code in the [Languages](../languages/README.md#rules) file, for example `script = "Hebr"`.

Run `make check SDK=<sdk>` from the repository root for the host tests.
