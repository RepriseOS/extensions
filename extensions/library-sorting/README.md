# Library Sorting

Adds Sorting to Settings after Music Menu, choosing the order of three album lists. Each starts on the stock order, and each row's pane describes the order chosen, such as Newest Albums First.

| Row | Choices |
|---|---|
| Cover Flow | Artist, Name, Year, Newest, Last Added |
| Albums | Name, Artist, Year, Newest, Last Added |
| Artist's Albums | Name, Year, Newest, Last Added |

Cover Grid follows the Cover Flow row. Its Artist choice is the stock order; while Album Artists runs the choice reads Album Artist, and the albums follow their Album Artist's Sort As; an album whose songs name several artists sorts under its Album Artist. The Albums row's Artist choice reads Album Artist then too. Name sorts Cover Flow by album name, then artist. Albums applies to the Albums list and to a genre's or a composer's albums, Artist's Albums to one artist's albums under Artists, Album Artists or a genre.

An album sorts by the artist shown under it: with Album Artists on, its Album Artist and that tag's Sort As, otherwise its Artist. Compilations sort under Various Artists. An album's year is the earliest year among its songs; albums with the same year sort by name, and albums without a year come last in Year and Newest. Albums with the same artist sort by name. Last Added puts the album whose newest song was added last first; albums added at the same moment sort by name, and albums without a date added come last.

The jump labels follow the order: the artist's first letter, the album's in Cover Flow's Name order, or in a year order the year, which the fast-scroll overlay shows on a wider box as 1995, or as '95 when the extension has no memory for the wider box. Last Added labels an album with the year its newest song was added, in UTC.

| | |
|---|---|
| Default | off |
| Memory | the extension image; about 20 bytes per album (24 in Last Added) and 1 KB while a list sorts, then two bytes per album for the jump labels of each sorted list; about 9 KB for the wider overlay box once a year shows |
| Settings | the three orders |
