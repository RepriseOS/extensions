# Hi-Res ALAC

Ported from Rockbox's ALAC decoder `lib/rbcodec/codecs/libalac` at Rockbox commit `acbe895`. The decoder is David Hammerton's ALAC decoder (MIT), with Rockbox's changes (GPL-2.0-or-later) and the ARM routines of its adaptive predictor by Michael Giacomelli (GPL-2.0-or-later). The changes for RepriseOS are noted at the top of each changed file. Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

Apple's player reduces 24-bit Apple Lossless (ALAC) to the 16 bits that the iPod plays by discarding the lowest 8 bits of every sample, which adds truncation distortion to quiet passages. This extension decodes such files itself and dithers them to 16 bits instead, in the same way as FLAC and Hi-Res WAV/AIFF. It also plays 16-bit ALAC at 88.2 and 96 kHz. Every other `.m4a` file remains with Apple's player.

| File | Plays as |
|---|---|
| ALAC of 16 bits up to 48 kHz | Apple plays it itself |
| ALAC of 24 bits | 16 bits with dither |
| 88.2 and 96 kHz | half the rate, through a low-pass filter |
| ALAC above 96 kHz or below 8 kHz, of 20 or 32 bits, or with more than two channels | Apple's player, as without the extension |
| AAC and every other `.m4a` file | Apple's player |

Files that iTunes or Music syncs play without any conversion: the extension claims every `.m4a` file in Music and decides from the sample description of the file, and the music database therefore remains unchanged. Seeking lands on the exact sample. A packet that fails to decode is skipped.

When a track opens, the extension reads the sample table of the first sound track in the file and stores 2 bytes for each packet of 4,096 samples. A file remains with Apple's player when its table does not fit this form:

- more than 131,072 packets, which is above about 3 h 20 min at 44.1 kHz, or 1 h 30 min at 96 kHz;
- a packet above 64 KB, or of more than 4,096 samples;
- audio chunks that are not in file order, or that overlap;
- a track timescale other than the sample rate of the track.

Decoding a file above 16 bits or 48 kHz requires more CPU time and battery than Apple's own playback.

It adds no entry to the codec list that sync tools read.

| | |
|---|---|
| Default | off |
| Memory | none while none of its files plays. About 50 KB plus the largest packet of the file while one plays, and 2 bytes per packet for each open file: about 13 KB for 10 minutes at 44.1 kHz |
| Settings | none |
