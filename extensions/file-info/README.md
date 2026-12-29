# File Info

Based on [File Info](https://github.com/RepriseOS/repriseos/blob/acbb928/payload/file_info.c), by lgreitis and paviro.

Adds File Info to the context menu (hold Select) of a song, podcast episode, iTunes U episode, audiobook, movie, TV episode or video playlist entry, and to the Now Playing context menu. The screen lists the item's tags and file properties.

| Media kind | Rows |
|---|---|
| Song | Title, Artist, Album Artist, Album, Year, Genre, Composer, Grouping, Comment, Duration, Track, Disc, Kind, Sample Rate, Bitrate, File Size, Volume Adjustment, Rating, Play Count, Last Played, Skip Count, Last Skipped, Date Added, Date Modified |
| Podcast episode | Title, Podcast, Artist, Category, Genre, Description, Release Date, Duration, Chapters, Kind, Sample Rate, Bitrate, File Size, Volume Adjustment, Play Count, Last Played, Date Added |
| iTunes U episode | as a podcast episode, with Album in place of Podcast |
| Audiobook | Title, Author, Book, Genre, Description, Duration, Chapters, Kind, Sample Rate, Bitrate, File Size, Volume Adjustment, Play Count, Last Played, Date Added |
| Music video | Title, Artist, Album Artist, Album, Year, Genre, Comment, Duration, Kind, Bitrate, File Size, Volume Adjustment, Rating, Play Count, Last Played, Date Added |
| Movie, TV episode, rental | Title, Show, Year, Genre, Description, Release Date, Duration, Kind, Bitrate, File Size, Volume Adjustment, Rating, Play Count, Last Played, Date Added |

Rows without a value are left out. Album Artist shows while the Album Artists extension runs, for songs whose Album Artist differs from their Artist.

| Row | Format |
|---|---|
| Kind | iTunes's file kind, such as "AAC audio file" |
| Track, Disc | "3 of 12" when the total is known |
| dates | local time in the format of the iPod's language, such as "Mar 5 2024 2:07 PM". The 24-Hour Clock setting applies |
| Volume Adjustment | the Sound Check offset as a percentage |
| Rating | stars out of five, or Unrated |
| File Size | MiB with one decimal |

| | |
|---|---|
| Default | on |
| Memory | image only |
| Settings | none |
