# Better Reboot

Better Reboot improves the restart of the iPod in two respects. The restart no longer causes a loud pop in connected speakers, and the last song is available again afterwards.

## The restart

The iPod is restarted in one of the following ways:

- **Menu and Center are held.** The hardware restarts the iPod after the buttons have been held for several seconds. During this time, the screen displays the text "Keep holding…". While both buttons are down, neither button triggers its usual action, such as the return to the main menu.
- **Restart Now** is chosen in **Settings > Better Reboot**. The play counts, the settings and all other data are stored before the restart, as with a restart by RepriseOS. In addition, **Settings > Main Menu** offers an optional row for the Main Menu, which is off by default and restarts the iPod immediately.

In both cases, the music fades out and pauses, and the screen darkens and displays the spinner of Apple's software. Afterwards, the audio chip is turned off in the same way as before the sleep of the iPod, and the voltage that the iPod supplies to a dock is lowered within one second by default. Normally, a restart interrupts this supply abruptly, which causes a loud noise at the audio output of the Universal Dock. For this reason, a restart from the menu requires approximately five seconds. If the buttons are released before the restart, everything is turned on again.

## Shutting down

**Shut Down** in **Settings > Better Reboot** turns the iPod off completely. All data are stored, and the music and the voltage for the dock are lowered, in the same way as before a restart. Afterwards, the hard drive is stopped, and the iPod is turned off through the function that Apple's software contains for this purpose. A button, a USB connection or an alarm turns the iPod on again. The start requires as much time as a restart, and the song returns paused.

Sleep, which begins when Play/Pause is held, remains more convenient for short breaks, since the iPod is then available immediately.

## The options

The following options are available in **Settings > Better Reboot**:

| Option | Values | Effect |
|---|---|---|
| Resume Song | On (default), Off | Determines whether the song returns after a restart. If the option is off, no song is stored, and a stored song is discarded. |
| Autosave | Off, 1, 2, 5 (default), 10, 15 or 30 minutes | Determines the interval at which the song is stored while the battery is almost empty. A short interval starts the hard drive more often. |
| Anti-Pop | Off, or 0.5 to 3 seconds in steps of 0.5 (default: 1 second) | Determines the time within which the voltage for the dock is lowered. With the value Off, the voltage remains unchanged until the restart. |

On the Universal Dock, a fade of one second eliminates the noise, whereas a fade of three seconds causes the same noise as no fade. For other docks, a different value may be suitable.

## The song

Normally, Apple's software starts without a song, and the queue has to be selected again. This extension stores the queue, the current song, the position within the song and the shuffled order in two files. Approximately one second after the main menu has appeared, the song is available again. The song always returns paused, and the Play/Pause button continues the playback.

The song is stored only in situations in which a restart is likely:

- **The iPod is restarted or shut down** in one of the ways above. The song is stored together with its position before the music fades out.
- **The iPod falls asleep.** Its battery may be empty before the next use. The song is stored once, and the sleep begins approximately one second later than usual.
- **The battery is almost empty.** While music is playing with less than about 5% of the charge and without external power, the song is stored every five minutes by default.

A stored song is discarded as soon as the reason no longer exists, which means that the buttons are released, the iPod is used again or the battery is charged. In addition, each stored song returns only once. An old song can therefore not appear after a later restart. After a crash during normal use, the iPod starts without a song, as it does without this extension. In return, the extension does not access the storage during normal playback.

Nothing returns if the current song has been deleted or if a video was playing. Other songs that have been deleted are omitted. A song that has been selected before the return continues, and the stored queue is discarded.

| | |
|---|---|
| Memory | image, plus 8 bytes per song in the queue for the duration of a save, and 320 KB while the screen is darkened |
| Files | `place.bin` (28 bytes) and `queue.bin` (8 bytes per song) in `Reprise/Data/Extensions/better-reboot` |
| Settings | the three options, and whether the row is on the Main Menu |
