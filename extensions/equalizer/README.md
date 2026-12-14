# Equalizer

Partly adapted from the RepriseOS core's [Custom EQ](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/custom_eq.c), [EQ audio path](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/eq_audio.c), [EQ canvas](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/eq_canvas.c) and [filter design](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/eq_coefficients.c), by lgreitis and paviro.

Plays Apple's EQ presets without distortion on loud passages and adds a Custom preset with five bands. Each preset is lowered by its peak gain to keep loud passages from clipping.

The EQ list gains Custom after Apple's presets. While Custom is selected, an Edit EQ row after EQ shapes it. The wheel picks a band, and Select steps into its parameters and edits one. Holding Select resets the highlighted band or parameter. On a band that is off, only Type and Precut can be picked. Gain, Frequency and Q are greyed. Changes apply immediately. Moving the Hold switch shows the response curve. Custom keeps playing on tracks with their own EQ setting, as Flat does.

Each of the five bands has:

| Parameter | Range | Default |
|---|---|---|
| Type | off, peaking, low shelf, high shelf | low shelf, peaking, high shelf, off, off |
| Frequency | 20 Hz to 20 kHz | 60 Hz, 1 kHz, 8 kHz, 250 Hz, 4 kHz |
| Q | 0.3 to 4.0 | 0.7 |
| Gain | -12 to +12 dB | 0 dB |
| Precut, for the whole preset | automatic (the peak gain) or fixed down to -10 dB | automatic |

Turned on during playback, the extension takes over at the next track or preset change. Turning it off with Custom selected sets the EQ to Off.

| | |
|---|---|
| Default | on |
| Memory | image only |
| Settings | the Custom preset and whether the Edit EQ row shows |
