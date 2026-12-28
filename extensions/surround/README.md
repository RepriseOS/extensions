# Surround

Based on Rockbox's Haas surround (`lib/rbcodec/dsp/surround.c`) by Chiwen Chang, GPL-2.0-or-later.

Widens the stage for headphones. The right channel arrives a few milliseconds after the left, which the ear hears as space. A band you choose, where voices sit, stays in place. Runs at its own stage of the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md), after Fatigue Reduction and before Channels.

Settings > Surround shows the band and the delayed parts, with the values below. Select edits a value and holding Select resets it. Changes apply immediately and are saved. Switching off keeps every value. While off, the other values are greyed. Only State can be picked.

| Value | Range | Default |
|---|---|---|
| State | Off or On | Off |
| Delay | 5, 8, 10, 15 or 30 ms | 10 ms |
| Mix | 0 to 100 % in 5 % steps | 50 % |
| Emphasis | 0 to 99 % | 35 % |
| Low | 40 to 400 Hz in 40 Hz steps | 320 Hz |
| High | 600 to 8000 Hz in 200 Hz steps | 3400 Hz |
| Side only | Off or On | Off |

The band between Low and High stays in place. The right channel below and above it arrives late by the Delay. The delay pulls the image towards the left ear. Emphasis moves level to the late channel to bring it back. Side only keeps the centre of the mix in place in both ears. Mix blends the result with the original.

The Surround row sits after Sound Check and says Off or On.

| | |
|---|---|
| Default | off |
| Memory | about 6 KB while on |
| Settings | the switch, delay, mix, emphasis, low, high and side only |
