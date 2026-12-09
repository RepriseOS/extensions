# Codec

Based on [native codec playback](https://github.com/RepriseOS/repriseos/pull/110) by morgenman in RepriseOS.

The library the format extensions share: FLAC, Hi-Res WAV/AIFF, Opus, Vorbis and WavPack. It loads while one of them is on.

A format extension hands the library its codec when it loads. When Apple's player opens a file the codec claims, the library builds its own parser for it and installs its own decoder, the way Apple plays MP3 and AAC: the parser cuts the file into frames or packets as the player reads it into its cache, and the decoder turns one frame at a time into sound as it plays. The cache holds the compressed file, so a track reads from the disk in one burst and the disk sleeps for the rest of it. Apple's player does the rest: buffering, seeking, the output and the audio effects.

| Step | What it does |
|---|---|
| Read side | Apple's stream cache task reads the file in 64 KiB groups into its blocks; the format's framer marks each frame or packet, and a frame that runs past a block starts the next one |
| First block | The first block of a track, and the first after a seek, holds about a second of audio, so the sound starts before the rest of the file has been read |
| Decode side | Apple's decode task runs the format's decoder on one frame at a time, in parts when a frame holds more than the decoder's buffers, and commits up to 4,096 frames of 16-bit PCM per block to the output |
| Priority | While one of these decoders plays, the decode task runs below the user interface as long as the output queue is above half of its highest fill. Below that it runs at Apple's decode priority, above the user interface, until the queue is back above three quarters of its highest fill. The output queue holds about 0.7 s |
| Rate | Sources of 88.2 and 96 kHz are halved by a 63-tap half-band low-pass, flat within 0.001 dB to 20 kHz and at least 80 dB down from 28 kHz at 96 kHz in |
| Bit depth | Sources of more than 16 bits are rounded to 16 with triangular dither of one step |
| Channels | Mono and stereo; the formats skip files with more channels |
| Seeking | The parser positions the file before the target by what the decoder needs to settle, and the decoder drops the output before the target |
| Refused files | A file its format refuses, such as FLAC above 96 kHz, is marked unplayable until the iPod restarts. Next, Previous and the end of a track pass over it, and over several refused files in a row. Choosing one from a list plays the next playable track |
| Failed starts | A track that fails to start, such as a damaged file, MP3 and AAC included, is skipped. After three in a row the player stops |
| Codec list | The library adds each format that is on to `AudioCodecs` in SysInfoExtended, which sync tools can read over USB |

## For sync tools

The extensions play files in `iPod_Control/Music` named as iTunes names files there. Apple's player picks its parser by the file name's extension only.

| Database field (MHIT) | Write |
|---|---|
| filetype (+0x18) | `FLAC`, `OPUS`, `OGG `, `WV  `, `WAV ` or `AIFF` |
| location | the file's own extension: `.flac`, `.opus`, `.ogg`, `.oga`, `.wv`, `.wav`, `.aif`, `.aiff`, `.aifc` or `.afc` |
| size, length, bitrate | those of the file as it is |
| sample rate (+0x88, float) | the source's own rate, such as 96000.0 |
| sample rate (+0x3c, 16.16) | the source's rate when it is 65535 Hz or less, else 0 |

The iPod reads its rate from the float at +0x88 and falls back to +0x3c only when the float is zero. The rate in the database serves sorting and smart playlists; playback takes it from the file. Gapless fields are unused for these tracks: the decoders trim Opus and Vorbis to their exact length themselves.

Apple's own MP3 tracks play gapless when postgap holds the encoder's full padding, as LAME writes it in its header.

`AudioCodecs` in SysInfoExtended lists each format that plays, with `Mono`, `Stereo`, `Multichannel`, `MaximumSampleRate` and, for the lossless ones, `MaximumBitDepth`. A format that is off is absent from the list. On a stock iPod, or with the format off, a track in one of these formats appears in the library and stops at 0:00 until the listener skips it.

| | |
|---|---|
| Default | with its users |
| Memory | about 5 KB per open file of its formats, none without one; one decoder at a time, whose memory the format lists; 6.5 KB more while a source above 48 kHz plays |
| Settings | none |
