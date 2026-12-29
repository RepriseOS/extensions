# USB Audio In

Plays a computer's audio through the iPod's headphone jack. The iPod connects as a standard USB Audio 2.0 output named iPod, at 44.1 or 48 kHz with 16 bits.

Adds Settings > Computer, which picks what happens when a computer is plugged in:

- **Ask** shows a dialog with Disk and USB Audio. Menu closes it, and the iPod charges with its disk kept on the iPod.
- **Disk** connects as a disk, as without the extension.
- **USB Audio** connects as an audio output.

A choice lasts until the cable comes out. Chargers, car stereos and other accessories connect as without the extension.

In USB Audio mode, choose iPod as the computer's audio output. The iPod shows Computer Connected and the sample rate, and the backlight stays on. A track that plays on the iPod pauses. The computer's audio plays without the iPod's EQ and sound effects.

Holding Menu dismisses the status screen while USB audio continues. After 10 seconds without button or wheel input, the status screen returns and turns the backlight on. During a game, a video or the lock screen it waits until that ends. Unplugging the cable ends USB Audio and cancels the return.

- The computer's volume sets the iPod's volume, up to the Volume Limit. Unplugging brings back the volume the iPod had before.
- The wheel and the volume buttons of a headphone remote change the computer's volume while the computer plays. With a computer that leaves the volume to the iPod, they set the iPod's volume.
- Play/Pause, Next and Previous control the computer's player. So does the centre button of a headphone remote: one click for Play/Pause, two for Next, three for Previous.

With Debugging on in [Developer Tools](../developer-tools/) and its Disk Mode off, the disk stays on the iPod and Settings > Computer has no effect. `reprise debug mount` gets the disk without a question.

| | |
|---|---|
| Default | Ask |
| Memory | image only while idle; a 16 KiB audio buffer while USB Audio is connected, and the core's 8 KiB USB task from the first USB Audio connection until restart |
| Settings | Computer |
