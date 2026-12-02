# Library Sorting

Adds Sorting to Settings after Music Menu, choosing the order of the album lists and the track lists. Each starts on the stock order, and each row's pane describes the order chosen, such as Newest Albums First.

| Row | Choices |
|---|---|
| Cover Flow | Artist, Name, Oldest, Newest, Last Added |
| Albums | Name, Artist, Oldest, Newest, Last Added |
| Artist's Albums | Name, Oldest, Newest, Last Added |
| Songs | Name, Artist, Album, Year, Last Added |
| Audiobooks | Name, Author, Last Added |
| Movies | Name, Year, Last Added |
| Music Videos | Album, Name, Year, Last Added |

Cover Grid follows the Cover Flow row. Its Artist choice is the stock order; while Album Artists runs the choice reads Album Artist, and the albums follow their Album Artist's Sort As; an album whose songs name several artists sorts under its Album Artist. The Albums row's Artist choice reads Album Artist then too. Name sorts Cover Flow by album name, then artist. Albums applies to the Albums list and to a genre's or a composer's albums, Artist's Albums to one artist's albums under Artists, Album Artists or a genre.

An album sorts by the artist shown under it: with Album Artists on, its Album Artist and that tag's Sort As, otherwise its Artist. Compilations sort under Various Artists. An album's year is the earliest year among its songs; albums with the same year sort by name, and albums without a year come last in Oldest and Newest. Albums with the same artist sort by name. Last Added puts the album whose newest song was added last first; albums added at the same moment sort by name, and albums without a date added come last.

Songs is Music > Songs, Audiobooks is Music > Audiobooks, Movies is Videos > Movies, and Music Videos is the All Albums list and one artist's list under Videos > Music Videos. Each track list takes one of the stock orders, Music Videos starting on its stock Album order: Name by title; Artist and Author by the artist as the stock lists sort it, then album and track; Album by album, then disc and track; Year from the earliest year, then as Artist; Last Added from the song added last, songs added at the same moment from Z to A by title. Playing from a list and adding one of its songs to On-The-Go follow its order; adding a whole artist under Music Videos to On-The-Go takes the stock order.

The jump labels follow the order: the artist's first letter, the album's in Cover Flow's Name order, or in a year order the year, which the fast-scroll overlay shows on a wider box as 1995, or as '95 when the extension has no memory for the wider box. Last Added labels an album with the year its newest song was added, and a song with the year it was added, in UTC. A track list labels its rows with the first letter of the title, artist or album, or the year.

| | |
|---|---|
| Default | off |
| Memory | the extension image; about 20 bytes per album (24 in Last Added) and 1 KB while a list sorts, then two bytes per album for the jump labels of each sorted list; about 9 KB for the wider overlay box once a year shows; for a track list in Year or Last Added, the stock order of the library in that mode, freed once no row asks for it |
| Settings | the seven orders |
