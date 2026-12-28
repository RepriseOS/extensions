# Scripts

Hebrew and emoji appear in menus, song lists, Cover Flow and File Info. You can also see them while a song plays.

| | |
|---|---|
| Default | On |
| Settings | Settings > Appearance > Emoji, below Font. Settings > Emoji when Appearance is off, missing or has no Font row |
| Memory | 16,076 bytes for the module image. Up to 32 emoji stay in memory, 1,083 bytes each in colour and 361 bytes in Monochrome. Each emoji seen recently also keeps a record of up to 44 bytes, at most 96 records. Once right-to-left text is displayed, 25,800 bytes for the module that orders it. From then on it loads at every start. Once Hebrew is selected or displayed, 4,871 bytes for outlines and up to 784 bytes for reordered labels. Allocator overhead is not included. |
| Storage | 9.5 MB, mostly the three emoji files. Scripts reads them from disk while emoji show. |

## Emoji

| Choice | How emoji look |
|---|---|
| 3D (default) | Shaded, in full colour |
| 2D | Flat, in full colour |
| Monochrome | Match the text colour, including on the selected row |
| Off | Use the iPod's original display |

Three faint dots show in place of an emoji while it loads. The iPod handles emoji that the chosen font lacks. With Emoji off, some emoji in Hebrew titles appear as spaces. The surrounding letters stay visible.

## Hebrew

With [Languages](../languages/) installed, choose Hebrew in Settings > Language. Hebrew reads from right to left. English words and numbers keep their usual order.

Long Hebrew titles scroll from the right edge. Fixed rows show an ellipsis on the left. Cover Flow centres the title.

## Building the emoji fonts

Run `python3 tools/make_emoji.py DIRECTORY` from this folder. See the [converter](tools/make_emoji.py) for source files and versions. Each emoji is a 19-pixel tile, the size of song titles. Smaller text averages the tile down to its size.

## Adding a script

Set the RTL flag for right-to-left scripts. Scripts with letters that change shape depending on their neighbours need separate shaping support.

1. List the script's characters under its lowercase code in `REPERTOIRES` in `tools/make_outlines.py`.
2. With fontTools installed, run `python3 tools/make_outlines.py FONT glyphs/<code>.outlines --script <code>` from this directory. Hebrew uses Noto Sans Hebrew Regular 3.001. Add the font to `credits.toml` with its licence and copyright line, reserved font name included. A licence without a text in the SDK needs its file in `assets/`. Run `python3 <SDK>/credits.py write credits.toml --kind extension` to update `NOTICE` and `LICENSE`.
3. Add the file to `manifest.toml` as an `[[asset]]` named `outlines-<code>` with the same preload and compression settings as `outlines-hebr`.
4. Add a row to `scripts[]` in `script_table.c`. Give the ISO 15924 code, inclusive codepoint range, first unused glyph index, right-to-left flag and asset name. Reserve one index per codepoint in the range. Raise `SCRIPT_COUNT` and ensure `SCRIPT_MAX_SPAN` covers the widest range rounded up to a multiple of eight.
5. Set the script code in the [Languages](../languages/README.md#rules) file, for example `script = "Hebr"`.

Run `make check SDK=<sdk>` from the repository root for the host tests.
