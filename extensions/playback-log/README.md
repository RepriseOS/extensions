# Playback Log

Logs the tracks you play to a file at the disk root, for scrobbling and listening reports. Turn it on in Settings > Playback Log. A track is logged when it ends, is skipped or is replaced. Keep the iPod's clock and time zone correct.

The default `.scrobbler.log` works with Rockbox and Audioscrobbler importers. Submit it with a desktop uploader.

## Reports

For other reports, create `/Reprise/playback-log.cfg` and reboot:

```ini
format=both
include_podcasts=0
include_audiobooks=0
columns=start_utc,artist,album,title,listened_ms,length_ms,ended
```

- `format`: `scrobbler` (default), `detailed`, or `both`.
- `include_podcasts` and `include_audiobooks` take `0` or `1`. Both default to `0`.
- `columns` selects and orders the detailed fields below. Without it, the report has every field in table order. The scrobbler format stays fixed.
- Blank lines, surrounding whitespace and lines starting with `#` are allowed.
- Unknown or invalid settings are ignored. The last valid value for a setting wins.
- An empty, duplicate or unknown column voids the whole `columns` list.
- A file over 1 KiB uses the defaults. Lines over 511 bytes are ignored.

The full detailed report is `playback-v3.tsv`. A custom column list writes `playback-v3-XXXXXXXX.tsv`, with a suffix that matches the list. Changing the columns starts a new file. Going back to a list appends to its file. Tags are cut at 255 bytes. Tabs and newlines in tags become spaces.

## What counts

A scrobbler row is `L` after half the track or four minutes of listening, whichever comes first, for tracks over 30 seconds. Other rows are `S`. Pauses and seeks are left out of the time listened. Turning the log on mid-track starts counting from there. Detailed reports keep shorter plays too.

Rows are saved when a track ends or is left. A play in progress is lost on a reset or power loss.

| Column | Meaning |
|---|---|
| `version` | Row format version, currently `3`. |
| `session` | First logged time after boot, `YYYYMMDD-HHMMSS` (local). Groups rows per boot. |
| `end_utc` | When the track stopped, Unix seconds UTC. |
| `utc_offset` | iPod time zone including DST, `+HH:MM`. |
| `start_local` | Local time when logging first saw this play. |
| `end_local` | When the track stopped, iPod local time `YYYY-MM-DD HH:MM:SS`. |
| `listened_ms` | Time played, without pauses and seeks. |
| `length_ms` | Track duration. |
| `percent` | `listened_ms` as a percentage of `length_ms`; rewinding can push it over 100. |
| `ended` | `end` (played to the end), `skip` (next/previous button), `change` (another selection or stop). |
| `apple` | `played` or `skipped` when the iPod updated that counter, otherwise `none`. |
| `artist`, `album`, `title` | Tags from the iTunesDB. |
| `album_artist` | The Album Artist from the Album Artists extension while it runs, when it differs from the artist; otherwise empty. |
| `track`, `disc`, `year` | Numbers from the iTunesDB, `0` when missing. |
| `genre`, `composer` | Tags from the iTunesDB. |
| `bitrate` | Average kbps from the iTunesDB. |
| `sample_rate` | Hz from the iTunesDB. |
| `rating` | Stars, 0-5. |
| `play_count`, `skip_count` | The track's counters after this playback. |
| `shuffle` | `on` or `off` for the playing queue. |
| `repeat` | `off`, `one` or `all`. |
| `queue_pos`, `queue_len` | Position in the playing queue (1-based) and its length. |
| `persistent_id` | iTunes Persistent ID (16 hex digits), the same ID iTunes shows for the track. |
| `start_utc` | Unix UTC seconds when logging first saw this play. |
| `position_ms` | Final playback position. |

| | |
|---|---|
| Default | off |
