# FLAC

Ported from Rockbox's FLAC decoder `lib/rbcodec/codecs/libffmpegFLAC`. The decoder is FFmpeg's FLAC decoder by Alex Beregszaszi and Michael Niedermayer (LGPL-2.0-or-later), ported to Rockbox by Dave Chapman. Its bit reader headers come from Rockbox's `lib/rbcodec/codecs/lib` (LGPL-2.1-or-later). Its ARM routines are by Thom Johansen, Michael Giacomelli and Ciro Iriarte (GPL-2.0-or-later). Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS. The SM1 programs are written for the [x17](https://github.com/manz/x17) assembler by Emmanuel Peralta (MIT).

Plays FLAC files named `.flac` in Music, like any other track. Seeking lands on the exact sample. A frame that fails its checksum plays as silence of its length, so the track keeps its timing. Files with more than two channels, a rate below 8 kHz, blocks of more than 16,384 samples or a stated frame size above 128 KB are skipped. A file that states no frame size plays, and a frame above 128 KB in it is lost.

| Source | Plays as |
|---|---|
| 4 to 16 bits | the samples as they are |
| 17 to 32 bits | 16 bits with dither |
| up to 48 kHz | its own rate |
| above 48 kHz, up to 96 kHz | half the rate, through a low-pass filter |
| above 96 kHz | skipped: decoding takes more than half the iPod's CPU |

The iPod plays at most 16 bits at 48 kHz. Files up to 48 kHz and 16 bits (block size up to 4,096 samples) decode directly on the SM1 audio coprocessor. Wider or higher-rate files decode on ARM and offload rate halving and triangular dither to SM1. Files above 16 bits or 48 kHz are converted down to 16-bit 44.1/48 kHz and use more CPU time and battery.

A sync tool puts the files on the iPod. The [codec library](../codec/README.md) describes what it writes into the music database.

While it is on, the iPod reports FLAC up to 96 kHz and 32 bits in the codec list sync tools read.

Restart the iPod after you replace the extension over USB. Its FLAC files play again after the restart. If you copied new songs together with the extension, choose Settings > Folder Sync after the restart to add them.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB before the first FLAC file plays. About 120 KB while one plays, up to about 345 KB for files with large blocks. Half of the 120 KB is the decoder, which loads with the first FLAC file. The decoder leaves memory once the player no longer holds a FLAC song. After playback ends, the last song stays held until another one starts |
| Settings | none |
