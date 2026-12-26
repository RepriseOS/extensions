# WavPack

Ported from Rockbox's libwavpack `lib/rbcodec/codecs/libwavpack` by Conifer Software (BSD-3-Clause, see `libwavpack/LICENSE`), ported to Rockbox by Christian Gmeiner. Its ARM routines are by David Bryant (GPL-2.0-or-later). Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

Plays WavPack files named `.wv`, mono and stereo, lossless or hybrid, integer or float, in the encoder's fast and normal modes, in high mode up to 48 kHz, and in very high mode up to 16 bits and 48 kHz. Seeking lands on the exact sample. A hybrid file plays from its `.wv` alone; a correction file next to it is not read. Files with more than two channels or a rate below 8 kHz are skipped.

| Source | Plays as |
|---|---|
| up to 16 bits | the samples as they are |
| more than 16 bits and floats | 16 bits with dither |
| up to 48 kHz | its own rate |
| above 48 kHz, up to 96 kHz, fast and normal modes | half the rate, through a low-pass filter |
| above 48 kHz in high and very high modes | skipped: decoding takes half the iPod's CPU or more |
| above 96 kHz | skipped: decoding takes more than half the iPod's CPU |
| more than 16 bits in very high mode | skipped: the sound drops out while Cover Flow scrolls |

The iPod plays at most 16 bits at 48 kHz. Files with more bits or a higher rate are converted down to that and will not increase sound quality. Decoding them takes more CPU time and battery. A 24-bit 96 kHz file takes about two and a half times the CPU of a 16-bit 44.1 kHz one.

Each WavPack block decodes on its own, so the player keeps the compressed file in its cache and decodes one block at a time, in slices of 1,024 frames.

A sync tool puts the files on the iPod. The [codec library](../codec/README.md) describes what it writes into the music database.

While it is on, the iPod reports WavPack up to 96 kHz and 32 bits in the codec list sync tools read.

Restart the iPod after you replace the extension over USB. Its WavPack files play again after the restart. If you copied new songs together with the extension, choose Settings > Folder Sync after the restart to add them.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB before the first WavPack file plays. A few hundred bytes per open WavPack file. While one plays, the 21 KB decoder and about 14 KB plus a copy of the track's largest block, which holds up to a second of audio: around 100 KB for 16-bit 44.1 kHz, 200 KB for 24-bit 48 kHz, 125 KB for 24-bit 96 kHz and 155 KB for 32-bit float 96 kHz from the wavpack encoder. The decoder loads with the first WavPack file. The decoder leaves memory once the player no longer holds a WavPack song. After playback ends, the last song stays held until another one starts |
| Settings | none |
