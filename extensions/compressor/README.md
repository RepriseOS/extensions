# Compressor

Ported from Rockbox's compressor (`lib/rbcodec/dsp/compressor.c`) by Jeffrey Goode, GPL-2.0-or-later.

Turns loud passages down so quiet ones stay audible. Runs after Channels on the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md).

Settings > Compressor shows the curve and the values below it. Select edits a value and holding Select resets it. Changes apply immediately and are saved. Switching off keeps the values. While off, the other values are greyed. Only State can be picked.

| Value | Range | Default | What it does |
|---|---|---|---|
| State | Off, On | Off | turns the compressor on |
| Threshold | -3 to -24 dB in 3 dB steps | -12 dB | the level above which the gain comes down |
| Ratio | 2:1, 4:1, 6:1, 10:1, Limit | 4:1 | how much of a rise above the threshold reaches the output; Limit holds it at the threshold |
| Knee | Hard, Soft | Soft | Soft eases the gain in over 3 dB either side of the threshold |
| Makeup | Off, Auto | Auto | Auto lifts the output by what a full-scale signal lost |
| Attack | 0 to 30 ms in 5 ms steps | 5 ms | how quickly the gain comes down |
| Release | 100 to 1000 ms in 100 ms steps | 500 ms | how quickly it comes back up |

The gain follows both channels together, with the treble weighted up, as in Rockbox. Limit catches peaks before they play.

The Compressor row sits after Sound Check and says Off or On.

| | |
|---|---|
| Default | off |
| Memory | about 2 KB while on |
| Settings | the switch and the six values |
