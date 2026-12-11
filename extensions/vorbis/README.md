# Vorbis

Ported from Rockbox's Tremor `lib/rbcodec/codecs/libtremor` by the Xiph.Org Foundation (BSD-3-Clause, see `libtremor/COPYING`), ported to Rockbox by Marcoen Hirschberg. Its MDCT is Rockbox's `lib/rbcodec/codecs/lib` by the FFmpeg Project, Fabrice Bellard, Loren Merritt, Dave Hooper, Mohamed Tarek and Michael Giacomelli (LGPL-2.0-or-later, LGPL-2.1-or-later, see `lib/COPYING`, and GPL-2.0-or-later). The ARM and lookup headers in `lib` are Tremor's (BSD-3-Clause). Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

Plays Ogg Vorbis files named `.ogg` or `.oga`, mono and stereo, up to 48 kHz. Seeking lands on the exact sample. Files with more than two channels, above 48 kHz or with more than one stream, such as video, are skipped.

A sync tool puts the files on the iPod. The [codec library](../codec/README.md) describes what it writes into the music database.

While it is on, the iPod reports Vorbis up to 48 kHz in the codec list sync tools read.

| | |
|---|---|
| Default | off |
| Memory | none while no Vorbis file plays. About 140 to 150 KB while a Vorbis file plays, most of it the file's codebooks |
| Settings | none |
