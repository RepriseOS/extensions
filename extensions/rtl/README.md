# RTL Text

Shared right-to-left text rendering for native views, with glyph fallback,
bidirectional layout, and marquee support. Build with the RepriseOS SDK that
provides the named scalable-font, screen-glyph preload, and marquee sites.

The library owns the rendering hooks. Languages optionally requests glyphs at
startup for the supported RTL locale and its name in Settings → Language. The
core continues to load extension translations and append their glyphs.
RightFlow requests glyphs for music metadata and sets the overflow policy.

The bundled Hebrew pack contains regular and bold glyphs. The library reads
it before the screen glyph cache builds when either consumer requests that script.
The library image and its bidirectional tables load at boot.

Run `make check SDK=/path/to/rvx-sdk` to exercise mixed text, combining marks,
atlas decoding, and the native glyph bounds. See [NOTICE](NOTICE) for font
and SheenBidi sources.
