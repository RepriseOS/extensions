# Channels

Ported from Rockbox's channel modes (`lib/rbcodec/dsp/channel_mode.c`) by Thom Johansen and Michael Sevakis, GPL-2.0-or-later.

Narrows or widens the stereo image, or plays Mono, one channel in both ears, Karaoke or swapped channels. Runs on the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md) after Crossfeed and before the Compressor.

Settings > Channels sets the mode and the width. Select edits a value and holding Select resets it. Changes apply immediately and are saved.

| Mode | What plays |
|---|---|
| Stereo | the track as it is |
| Mono | both ears hear the average of the channels |
| Left Only | both ears hear the left channel |
| Right Only | both ears hear the right channel |
| Karaoke | the difference between the channels, which removes a voice mixed in the centre |
| Swap | the channels exchanged |
| Custom | the image at Width: 0 to 250 % in 5 % steps, 100 % by default |

Below 100 %, each channel takes in part of the other, down to Mono at 0 %. Above 100 %, each channel loses part of the other and the image widens. Every width stays clear of clipping.

The Channels row sits after Sound Check and shows the mode, or the width under Custom.

| | |
|---|---|
| Default | off |
| Memory | image only |
| Settings | mode and width |
