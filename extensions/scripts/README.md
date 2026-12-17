# Scripts

Draws the scripts Apple's fonts lack in Apple's menus, song lists, Cover Flow, Now Playing and File Info. A new script is added here, as [Adding a script](#adding-a-script) describes.

Scripts draws Hebrew. Apple's FreeType rasterizer draws Noto Sans Hebrew Regular outlines at each font's requested size. Scripts thickens the same outlines for bold text.

Hebrew reads right to left. A line that mixes Hebrew with Latin text or numbers follows the Unicode bidirectional algorithm. A title that starts in Hebrew and runs too long is cut at its end, on the left. Static rows show the ellipsis on the left. A scrolling title starts at the right edge, fades on the left and moves right to show the rest. Cover Flow keeps centered captions.

The Languages extension shows a language whose file names a script, such as Hebrew's `script = "Hebr"`, while Scripts draws that script.

| | |
|---|---|
| Default | on |
| Memory | 37,564 bytes for the module image. Once Hebrew is selected or displayed, 4,871 bytes for outlines and up to 784 bytes for reordered labels, excluding allocator overhead. Apple's glyph cache grows with the characters shown. |
| Settings | Settings > Appearance > Emoji when Appearance is enabled, otherwise Settings > Emoji |

The label cache keeps up to three reordered strings of at most 127 bytes each, alongside their original text. Scripts adds only characters it has seen and keeps the outlines until reboot.

## Emoji

**Colour** (default) uses Scripts Emoji Colour, converted from Noto 3D. **Monochrome** uses Scripts Emoji Mono, converted from Noto Emoji and tinted with the current text colour. **Off** leaves emoji to Apple. All three choices preserve Hebrew.

Scripts recognises UTF-8 and paired CESU-8 surrogates. It groups joined emoji, skin tones, keycaps and flags before reordering a label. A text presentation selector keeps the original character. For BMP symbols such as ©, use the emoji presentation selector to request an emoji. The colour font covers 3,944 fully qualified Emoji 17.0 sequences and the monochrome font covers 3,789. Unavailable sequences fall back to Apple.

The renderer reserves three spaces per cluster on Apple's 32-bit text surface. The 15 × 15 strike fits the song list at native resolution. Narrower slots sample a smaller square. Labels must fit in 767 bytes and can have up to 32 substitutions. Labels containing U+2460 through U+247F bypass substitution because these neutral characters identify clusters during reordering.

The cache starts empty. A UI timer opens only the active font and reads a 384-byte index bucket and the matching tile for a new key. Up to 32 keys can hold pixels. Another 32 can retain lookup results without pixels, and up to 32 additional requests can wait for the timer. On the iPod a record takes 12 bytes plus the UTF-8 key (up to 32 bytes), excluding allocator overhead. Colour tiles take 675 bytes each (RGB565 and eight-bit coverage), monochrome masks 225. Switching modes cancels pending reads, frees all entries and redraws the screen. The loader verifies the entire package at boot.

In Songs, Albums, Artists and Playlists, Scripts scans up to 32 nearby rows in batches of six on a UI timer. As the window moves, completed scans skip overlapping rows. Up to eight new emoji can wait for speculative loading at a time. These requests leave the first 16 cache entries in place. Drawing a label gives its emoji priority. Scrolling ahead of the scan or through many distinct emoji can still require a later redraw. Off disables scanning.

### Regenerating the fonts

Download the sources pinned in [NOTICE](../../NOTICE) as `color.ttf`, `mono.ttf` and `emoji-test.txt` in one directory. Use the actual 3D font from Git LFS. Both converted fonts remain under SIL OFL 1.1 and ship as separate assets with their licences. The Unicode data is covered by `assets/LICENSE.unicode`.

Run `python3 tools/make_emoji.py DIRECTORY` here with fontTools 4.69.1, Pillow 13.0.0 (FreeType 2.14.3, RAQM 0.11.0, HarfBuzz 14.5.0) and uharfbuzz 0.57.0. The converter checks input hashes, indexes sequences that shape to one glyph in the respective font and generates `emoji_symbols.inc` for BMP characters with default emoji presentation. It filters the 55 ppem colour strike and bold monochrome outlines with Lanczos before quantising colour.

## Adding a script

Setting the RTL flag enables bidirectional ordering and the shared label cache. Lines whose first strong character is RTL also use left-side truncation and the mirrored marquee fade. Scripts that change letter forms based on their neighbors need separate shaping support.

1. List the script's characters under its lowercase code in `REPERTOIRES` in `tools/make_outlines.py`.
2. With fontTools installed, run `python3 tools/make_outlines.py FONT glyphs/<code>.outlines --script <code>` from this directory. Hebrew uses Noto Sans Hebrew Regular 3.001. Record the font in `NOTICE` and include its licence in `assets/`.
3. Add the file to `manifest.toml` as an `[[asset]]` named `outlines-<code>` with `preload = "never"` and `compress = false`.
4. Add a row to `scripts[]` in `script_table.c` with the ISO 15924 code, inclusive codepoint range, first unused glyph index, right-to-left flag and asset name. Reserve one index per codepoint in the range. Raise `SCRIPT_COUNT` and ensure `SCRIPT_MAX_SPAN` covers the widest range rounded up to a multiple of eight.
5. Set the script code in the [Languages](../languages/README.md#rules) file, for example `script = "Hebr"`.

Run `make check SDK=<sdk>` from the repository root for the host tests.
