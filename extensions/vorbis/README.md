# Vorbis

Ported from Rockbox's Tremor `lib/rbcodec/codecs/libtremor` by the Xiph.Org Foundation (BSD-3-Clause, see `libtremor/COPYING`), ported to Rockbox by Marcoen Hirschberg. Its MDCT is Rockbox's `lib/rbcodec/codecs/lib` by the FFmpeg Project, Fabrice Bellard, Loren Merritt, Dave Hooper, Mohamed Tarek and Michael Giacomelli (LGPL-2.0-or-later, LGPL-2.1-or-later, see `lib/COPYING`, and GPL-2.0-or-later). The ARM and lookup headers in `lib` are Tremor's (BSD-3-Clause). Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

Plays Ogg Vorbis files named `.ogg` or `.oga`, mono and stereo, up to 48 kHz. Seeking lands on the exact sample. Files with more than two channels, above 48 kHz or with more than one stream, such as video, are skipped.

A sync tool puts the files on the iPod. The [codec library](../codec/README.md) describes what it writes into the music database.

While it is on, the iPod reports Vorbis up to 48 kHz in the codec list sync tools read.

Restart the iPod after you replace the extension over USB. Its Vorbis files play again after the restart. If you copied new songs together with the extension, choose Settings > Folder Sync after the restart to add them.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB before the first Vorbis file plays. About 240 to 250 KB while a Vorbis file plays. 98 KB of that is the decoder, which loads with the first Vorbis file. Most of the rest is the file's codebooks. The decoder leaves memory once the player no longer holds a Vorbis song. After playback ends, the last song stays held until another one starts |
| Settings | none |
