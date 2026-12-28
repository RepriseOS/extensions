# Hi-Res WAV/AIFF

Plays the WAV files Apple's player skips, AIFF files, and AIFF-C files of the four types the table lists. Other AIFF-C files go to Apple's player. Playback through Apple's player is based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

| File | Plays as |
|---|---|
| WAV PCM (format 1) up to 16 bits and 48 kHz, one or two channels | Apple plays it itself |
| WAV and AIFF of 24 or 32 bits, integer or float | 16 bits with dither |
| 88.2 and 96 kHz | half the rate, through a low-pass filter |
| above 96 kHz, below 8 kHz, or more than two channels | skipped: above 96 kHz the conversion takes more than half the iPod's CPU |
| AIFF-C `NONE`, `sowt`, `fl32` and `fl64` | as AIFF |

The iPod plays at most 16 bits at 48 kHz. Files with more bits or a higher rate are converted down to that and will not increase sound quality. Decoding them takes more CPU time and battery. A 24-bit 96 kHz file takes more than twice the CPU of a 24-bit 48 kHz one.

It reports WAV and AIFF up to 96 kHz and 32 bits in the codec list sync tools read.

| | |
|---|---|
| Default | off |
| Memory | about 2 KB while none of its files plays, 12 KB on a hard disk. About 45 KB while one plays |
| Settings | none |
