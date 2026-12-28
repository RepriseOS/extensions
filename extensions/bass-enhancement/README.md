# Bass Enhancement

Based on Rockbox's perceptual bass enhancement (`lib/rbcodec/dsp/pbe.c`) by Chiwen Chang, GPL-2.0-or-later.

Fills out the bass and clears the mids with five fixed filters: a lift at 64 Hz and at 2 kHz, a cut at 7.5 kHz and at 10 kHz, and a shelf that lifts the top above 16 kHz. Runs at its own stage of the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md), after Crossfeed and before Fatigue Reduction.

Settings > Bass Enhancement shows the response of the chosen strength. The wheel picks a strength and holding Select resets it to Off. Changes apply immediately and are saved.

| Strength | 64 Hz | 2 kHz | 7.5 kHz | 10 kHz | Above 16 kHz |
|---|---|---|---|---|---|
| Off | the track as it is | | | | |
| 25 % | +1.3 dB | +1.5 dB | -2.1 dB | -0.7 dB | +1.3 dB |
| 50 % | +2.7 dB | +2.9 dB | -4.1 dB | -1.5 dB | +2.7 dB |
| 75 % | +4.0 dB | +4.4 dB | -6.2 dB | -2.2 dB | +4.0 dB |
| 100 % | +5.3 dB | +5.8 dB | -8.2 dB | -2.9 dB | +5.3 dB |

The whole response is lowered by its largest lift to keep loud passages from clipping. The filters work at 44.1 and 48 kHz. Other sample rates play unchanged.

The Bass Enhancement row sits after Sound Check and shows the strength.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB while on |
| Settings | strength |
