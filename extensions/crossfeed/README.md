# Crossfeed

Ported from Rockbox's crossfeed (`lib/rbcodec/dsp/crossfeed.c`) by Thom Johansen, Bertrik Sikken and Michael Sevakis, GPL-2.0-or-later. Simple is Jan Meier's passive circuit.

Feeds a delayed, filtered part of each headphone channel into the other, as with speakers. Runs first on the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md).

Settings > Crossfeed shows what each ear hears, with Mode and the Custom values below. Select edits a value and holding Select resets it. Changes apply immediately and are saved. The Custom values stay set when the mode changes.

| Mode | What plays |
|---|---|
| Off | the track as it is |
| Simple | Meier's circuit, with no settings |
| Custom | each channel reaches the other after about 300 µs, with its highs turned down, and the direct path is lowered; set by the values below |

Outside Custom only Mode can be picked. The other values are greyed and show what Off or Simple plays. For Simple, Direct and Cross are its levels in the bass.

| Value | Range | Default |
|---|---|---|
| Direct | -6.0 to 0.0 dB in 0.5 dB steps | -1.5 dB |
| Cross | -12.0 to -3.0 dB in 0.5 dB steps | -6.0 dB |
| Highs | -24.0 to -6.0 dB in 0.5 dB steps | -16.0 dB |
| Cutoff | 500 to 2000 Hz in 100 Hz steps | 700 Hz |
| Precut | Auto, or 0.0 to -6.0 dB in 0.5 dB steps | Auto |

Cross is the level of the other channel below the Cutoff. Highs is its level above. Precut lowers both paths to keep loud passages from clipping. Auto picks the smallest step that is enough.

The Crossfeed row sits after Sound Check and shows the mode.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB while on |
| Settings | mode, the four shape values and the precut |
