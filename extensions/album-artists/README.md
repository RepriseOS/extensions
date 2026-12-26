# Album Artists

Partly adapted from [Album Artists](https://github.com/RepriseOS/repriseos/blob/bfedd72/payload/album_artists.c) and its [index](https://github.com/RepriseOS/repriseos/blob/bfedd72/payload/album_artists_index.h), by lgreitis.

Adds Album Artists after Artists in Music, and optionally to the main menu. It lists the library by the iTunes Album Artist tag, with the Artist as the fallback. Opening a group shows its albums with their artists and artwork. Settings > Music Menu and Main Menu show or hide the two rows.

| | |
|---|---|
| Sort | the Sort Album Artist or Sort Artist tag when iTunes set one; otherwise the name, with Apple's rules for leading articles |
| Jump letters | from the Sort As text, "#" for digits and symbols |
| No artist | one "Unknown" group |

Every album list, from Albums to Cover Flow, shows one row per album and Album Artist. Two albums of one name by different artists stay apart. An album whose songs have several artists is one row under its Album Artist. A song list opened from a row shows each song with its own Artist. Compilations and songs without an album group by the album name, as on a stock iPod.

File Info shows an Album Artist row for songs whose Album Artist differs from their Artist.

A library can hold 65,535 different combinations of Album Artist and Sort As tags. Songs past that count appear under their Artist.

| | |
|---|---|
| Default | on |
| Memory | about 10 bytes per song whose Album Artist differs from its Artist or that has a Sort As tag, plus the tag text; more while the library loads and while a list is open |
| Settings | the two menu visibility flags |
