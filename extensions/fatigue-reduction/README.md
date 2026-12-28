# Fatigue Reduction

Ported from Rockbox's auditory fatigue reduction (`lib/rbcodec/dsp/afr.c`) by Chiwen Chang, GPL-2.0-or-later.

Takes the edge off the upper mids and treble for long listening. Uses four fixed filters: a bell at 8 kHz with a shelf above it, a bell at 3.15 kHz and a low shelf below 200 Hz. Runs at its own stage of the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md), after Bass Enhancement and before Surround.

Settings > Fatigue Reduction shows the response of the chosen strength. The wheel picks a strength and holding Select resets it to Off. Changes apply immediately and are saved.

| Strength | 8 kHz bell | 3.15 kHz bell | Low shelf |
|---|---|---|---|
| Off | the track as it is | | |
| Weak | -2.9 dB | -1.3 dB | 0 dB |
| Moderate | -5.8 dB | -2.9 dB | -0.5 dB |
| Strong | -7.2 dB | -4.8 dB | -0.5 dB |

The filters work at 44.1 and 48 kHz. Other sample rates play unchanged.

The Fatigue Reduction row sits after Sound Check and shows the strength.

| | |
|---|---|
| Default | off |
| Memory | about 1 KB while on |
| Settings | strength |
