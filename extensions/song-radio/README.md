# Song Radio

Play a song, hold Select in **Now Playing** and choose **Start Radio**.
Song Radio builds a mix of up to 25 songs from your library. The mix plays
after the current song, followed by the rest of the playback list. If a
selected song is already coming up, its first upcoming entry moves into the
mix. With Playback Queue installed, open **Up Next** to view, reorder or
remove songs from the mix.

## How songs match

The current song sets the genre, year, artist and album to compare. It
plays first and is left out of the picks. Other songs by the same artist
on the current album always use rule 5. All other songs use the first
rule they match.

| Priority | Match |
| --- | --- |
| 1 | Same genre, with a difference of 0 to 5 years. |
| 2 | Same genre, with a difference of 6 to 10 years. |
| 3 | Same genre, with a difference of more than 10 years or a missing year tag. |
| 4 | Same artist, with different albums or a missing album tag on either song. |
| 5 | Same artist and same album. |
| 6 | Any remaining song with a difference of 0 to 10 years. The smaller difference ranks higher. |

Year differences count in either direction. A missing genre tag skips the
same-genre rules. Both songs need a year tag for a year comparison. Songs
that tie after these comparisons can vary each time you start Radio.

## How the mix fills and plays

1. Song Radio takes the highest-ranked matches, up to four tracks per
   artist. If the current song has no genre tag, its artist can contribute
   more. Tracks with no artist tag have no artist limit.
2. If the mix has fewer than 25 tracks, Song Radio fills the open slots
   with the best remaining matches and can take more than four by one artist.
3. If a full mix has no track by the current artist, the best rule 1–4 match
   by that artist takes the last selected slot, when available.
4. Song Radio spaces out tracks by each artist where possible. It takes the
   artist of the current song into account when it orders the mix.

If fewer than 25 songs qualify, Song Radio plays a shorter mix. If none
qualify, it shows **No Matching Songs** and the iPod continues with the
existing playback list.
