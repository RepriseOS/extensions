# RTL Text

Hebrew font fallback, bidirectional layout, and marquee rendering for native
text views. Build with the RepriseOS SDK that provides the named scalable-font,
screen-glyph preload, and marquee sites.

The library owns the rendering hooks. Languages optionally requests Hebrew
glyphs at startup for the Hebrew locale and its name in Settings → Language.
The core continues to load extension translations and append their glyphs.
RightFlow requests the Hebrew metadata fields and chooses left ellipsis and
right-to-left marquee motion.

The pack contains regular and bold glyphs. The library reads it before the
screen glyph cache builds when either consumer requests Hebrew. The library
image and its bidirectional tables load at boot.

Run `make check SDK=/path/to/rvx-sdk` to exercise mixed text, combining marks,
atlas decoding, and the native glyph bounds. See [NOTICE](NOTICE) for font
and SheenBidi sources.
