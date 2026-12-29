# Playback Log

Logs the tracks you play to files at the disk root, for scrobbling and listening reports. Turn it on in Settings > Playback Log. A track is logged when it ends, is skipped or is replaced. Keep the iPod's clock and time zone correct.

| Setting | Values |
|---|---|
| Enabled | On or Off |
| Format | Scrobbler writes `.scrobbler.log`. Detailed writes a report with the columns you choose. Both writes the two. |
| File Type | The report's file type, shown for Detailed and Both. TSV separates fields with tabs. CSV separates them with commas. |
| Columns | The report's columns, shown for Detailed and Both. With none ticked, the report has every column. |
| Column Order | The order of the chosen columns, shown for Detailed and Both with two or more columns |
| Podcasts, Audiobooks | Log podcast episodes and audiobooks too. Music is always logged. Videos and iTunes U are left out. |

Changes apply to the next track that ends. An existing `playback-log.cfg` of up to 1 KiB is imported once and then deleted. A file in `/Reprise` comes before one in `iPod_Control/Device`. Both are deleted. Settings > Playback Log holds its options.

## Scrobbler log

`.scrobbler.log` follows the Audioscrobbler 1.1 format that Rockbox writes. Desktop uploaders send it to Last.fm. A row is `L` after half the track or four minutes of listening, whichever comes first, for tracks over 30 seconds. Other rows are `S`.

## Report

The report with every column in table order is `playback-v3.tsv`. Another column list writes `playback-v3-XXXXXXXX.tsv`, with a suffix that matches the list. A CSV report ends in `.csv` instead. Changing the columns or the file type starts a new file. Going back to a list or file type appends to its file. A file whose header differs from its list is left alone, and that report stops until the settings change.

In Column Order, Select picks a column up and a second Select puts it on the highlighted row. Holding Select opens Move to Top, Move Up, Move Down, Move to Bottom and Reset Order. A column you untick keeps its place for when you tick it again.

Pauses, scans and seeks are left out of the time listened. Turning the log on mid-track starts counting from there. The report keeps plays of every length. Tags are cut at 255 bytes. Newlines in tags become spaces. In a TSV report, tabs in tags become spaces too. In a CSV report, a tag with a comma or a quote goes in quotes. Quotes inside it are doubled.

A finished track is saved when the disk runs next. RepriseOS saves waiting tracks before the iPod sleeps, connects as a disk or restarts. A crash or a reset loses tracks that still wait and the play in progress.

| Column | Columns screen | Meaning |
|---|---|---|
| `version` | Row Version | Row format version, `3` |
| `session` | Session | First logged time after boot, `YYYYMMDD-HHMMSS` (local). Groups rows per boot. |
| `end_utc` | End Time (UTC) | When the track stopped, Unix seconds UTC |
| `utc_offset` | Time Zone | iPod time zone including DST, `+HH:MM` |
| `start_local` | Start Time | Local time when logging first saw this play |
| `end_local` | End Time | When the track stopped, iPod local time `YYYY-MM-DD HH:MM:SS` |
| `listened_ms` | Time Listened | Time played, without pauses, scans and seeks |
| `length_ms` | Length | Track duration |
| `percent` | Percent Listened | `listened_ms` as a percentage of `length_ms`; rewinding can push it over 100 |
| `ended` | How It Ended | `end` (played to the end), `skip` (next or previous), `change` (another selection or stop) |
| `apple` | Counted As | `played` or `skipped` when the iPod updated that counter, otherwise `none` |
| `artist`, `album`, `title` | Artist, Album, Title | Tags from the iTunesDB |
| `album_artist` | Album Artist | The Album Artist from the Album Artists extension while it runs, when it differs from the artist; otherwise empty |
| `track`, `disc`, `year` | Track Number, Disc Number, Year | Numbers from the iTunesDB, `0` when missing |
| `genre`, `composer` | Genre, Composer | Tags from the iTunesDB |
| `bitrate` | Bit Rate | Average kbps from the iTunesDB |
| `sample_rate` | Sample Rate | Hz from the iTunesDB |
| `rating` | Rating | Stars, 0-5 |
| `play_count`, `skip_count` | Play Count, Skip Count | The track's counters after this playback |
| `shuffle` | Shuffle | `on` or `off` for the playing queue |
| `repeat` | Repeat | `off`, `one` or `all` |
| `queue_pos`, `queue_len` | Queue Position, Queue Length | Position in the playing queue (1-based) and its length |
| `persistent_id` | Persistent ID | iTunes Persistent ID (16 hex digits), the ID iTunes shows for the track |
| `start_utc` | Start Time (UTC) | Unix UTC seconds when logging first saw this play |
| `position_ms` | Stop Position | Final playback position |

| | |
|---|---|
| Default | off |
| Memory | image only while off; 1.2 KB more while it is on, plus the rows that wait for the disk |
| Settings | on or off, format, file type, columns and their order, podcasts, audiobooks |
