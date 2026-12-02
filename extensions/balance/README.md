# Balance

Shifts the sound towards one ear by turning the other down, for headphones and for hearing that differs between the ears. Runs last on the shared [output stage](https://github.com/RepriseOS/repriseos/blob/main/rvx-sdk/docs/audio.md), after the Compressor.

Settings > Balance sets the position with the wheel. Holding Select returns to Center. Each step from the centre turns the quieter ear down by 1 dB, up to 20 dB. The last step on each side plays one ear only. The louder ear keeps its level.

| Position | What plays |
|---|---|
| L only | the left ear alone |
| L 20 dB to L 1 dB | the right ear that much quieter |
| Center | both ears at full level |
| R 1 dB to R 20 dB | the left ear that much quieter |
| R only | the right ear alone |

Changes apply immediately and are saved. The Balance row sits after Volume Limit and shows the position.

| | |
|---|---|
| Default | off |
| Memory | image only |
| Settings | position |
