# Resume on Restart

Resume on Restart returns the last song after the iPod has been restarted. Normally, Apple's software starts without a song, and the queue has to be selected again.

This extension stores the queue, the current song, the position within the song and the shuffled order in two files. Approximately one second after the main menu has appeared, the song is available again. The song always returns paused, and the Play/Pause button continues the playback.

The song is stored only in situations in which a restart is likely:

- **Menu and Center are held.** The hardware restarts the iPod after the buttons have been held for several seconds. Within the first second, the extension stores the song together with its position. Afterwards, the music fades out and pauses, and the screen darkens and displays the spinner of Apple's software with the text "Keep holding…". While both buttons are down, neither button triggers its usual action, such as the return to the main menu.
- **The iPod falls asleep.** Its battery may be empty before the next use. The song is stored once, and the sleep begins approximately one second later than usual.
- **The battery is almost empty.** While music is playing with less than about 5% of the charge and without external power, the song is stored every five minutes.

A stored song is discarded as soon as the reason no longer exists, which means that the buttons are released, the iPod is used again or the battery is charged. In addition, each stored song returns only once. An old song can therefore not appear after a later restart. After a crash during normal use, the iPod starts without a song, as it does without this extension. In return, the extension does not access the storage during normal playback.

Nothing returns if the current song has been deleted or if a video was playing. Other songs that have been deleted are omitted. A song that has been selected before the return continues, and the stored queue is discarded.

The option **Resume Song** is located in **Settings**.

| | |
|---|---|
| Default | on |
| Memory | image, plus 8 bytes per song in the queue for the duration of a save, and 320 KB while the screen is darkened |
| Files | `place.bin` (28 bytes) and `queue.bin` (8 bytes per song) in `Reprise/Data/Extensions/resume-on-restart` |
| Settings | whether the last song returns after a restart |
