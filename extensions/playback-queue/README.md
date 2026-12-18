# Playback Queue

Partly adapted from [Play Next](https://github.com/RepriseOS/repriseos/blob/c997a51/payload/play_next.c) and [queue selection](https://github.com/RepriseOS/repriseos/blob/c997a51/payload/queue_selection.c), by lgreitis and brilliant-alien. The Up Next screen follows the one Alex Ball added in [e501359](https://github.com/RepriseOS/repriseos/commit/e501359).

Adds Play Next and Play Last to the context menu of a song, album, artist or audio podcast episode, and an Up Next screen. Play Next inserts at the front of the queue and Play Last at the end. Albums and artists keep their order. Up Next lists the upcoming items with their titles and artists or publishers.

| Action | Result |
|---|---|
| Select an item | plays it in Now Playing; it and the items before it leave the queue and stay in the history for Previous |
| Hold Select on an item | move it up or down, send it to the top or bottom, remove it, browse its album and artist, or open File Info |
| Clear Up Next, from the Up Next or Now Playing context menu | removes every upcoming item after a confirmation; the current item and repeat are kept |

Browse Album and Browse Artist work as in the stock song menus. A compilation track offers Browse Compilation. File Info shows while the File Info extension runs.

Adding items while nothing plays builds the queue, and Play/Pause starts the first item. Adding items while paused keeps playback paused. Playing a selection from the library replaces the queue.

Hold Select on Now Playing and choose Start Radio to add up to 25 songs from your library ahead of the other upcoming items. Songs already queued can move into the mix. The mix favours songs in the same genre from nearby years and other albums by the same artist. If there are open slots, it can add songs from the current album or from other genres within 10 years. If it still needs songs, it can use more than four tracks by one artist. Up Next opens so you can edit the mix.

Podcast episodes keep their saved position and played status. Video podcasts and whole shows stay out of the queue.

Up Next shows in Music by default. Settings > Music Menu and Settings > Main Menu choose where it shows.

| | |
|---|---|
| Default | on |
| Memory | image only |
| Settings | the two menu visibility flags |
