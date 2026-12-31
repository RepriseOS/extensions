# Folder Sync catalog reader

The reader walks an uncompressed little-endian iTunesDB. It exposes each track's
record span, ID, modification word, file size and location. It decodes type 2
UTF-16LE locations to relative UTF-8 paths. A missing location yields an empty
path. An unsupported encoding or unsafe path rejects the read. The reader skips
other datasets and does not authenticate the database.

## Cache contract

The Folder Sync Index (`.fsi`) is a private, disposable file.
The device adapter uses `rv_cache_open` for `catalog.fsi` in
`/Reprise/Cache/Extensions/<id>/`. Cores without the cache API read the
database directly. The caller supplies a unique generation for an immutable
snapshot on one volume. Pass NULL if that cannot be established. Size or
coarse modification time alone cannot identify a snapshot.

A cache contains a version, database size and generation, followed by track
records in database order and a footer with the record count and Adler-32.
The checksum detects accidental damage. It cannot establish trust. Records
are hints for locating source data. Verify the source before applying edits.
A cache hit says nothing about changes to media files.

The caller supplies aligned scratch space and a visitor. Copy anything needed
after the callback returns. Keep all effects provisional until COMPLETE. The
adapter calls restart to discard provisional results before retrying from the
database. On cancellation or database failure the caller discards the results.
The cache may be deleted at any time. It holds no user settings or history.

## Folder reader

`fat.c` lists the folders of a FAT32 volume from its sectors. It gives each
entry's name, size, time and first cluster in one read. It never writes.

A listing also reports the sectors that own the folder. A change to an entry
changes one of them. A folder with an end mark in its last cluster owns its
clusters. A folder without one also owns the table sector of its last cluster,
since the next entry needs a new cluster.

`tree.c` keeps the folders that a sync depends on in one block of words. The
block is also its saved form. It holds each folder's place in the tree, the
sectors it owns and a hash of its entries. An update copies every folder
without a written block and lists the others. A folder that cannot be read
stays marked until a later listing works.

`writes.c` records the blocks a computer wrote. A full record joins ranges, so
it can name blocks nobody wrote. It never leaves out a written block.

## Song tags

`tags_read` reads the tags of a song, the place of its cover and its Sound Check
value. It reads the start and the end of the file through one 16 KB window. For
MP3 it also sets the length and the padding for gapless playback.

`song.c` opens a file once for its tags and its length. MP3, M4A, WAV and AIFF
are known by name. Every other file that a format extension claims is a song
too, so a new extension needs no change here. `codec_inspect` gives its length
and says whether it plays. It tells a song that cannot play from a failed read,
and a failed read is tried again at the next sync.

The content of such a file says what kind of tags it has: ID3v2 at the start,
APE or ID3v1 at the end, FLAC, Ogg, WAV or AIFF. A format with other tags
registers a reader with `codec_bind_tags`. Codec before 0.2.10 has neither call.
Its `codec_probe` still gives the length.

## Writing the library

`writer.c` makes the new iTunesDB in one pass. Songs that stay go straight from
the old file to the new one. A new song is read, built by `row.c` and written at
once. Memory holds the ID, the numbers and the sort keys of each song, about
200 bytes with all lists. Songs, playlists and sections of other programs are
copied as they are. A deleted song leaves their playlists too.

`order.c` makes the ten sorted lists. It keeps each text once, sorts all texts
once and builds every list from that in linear time.

## Putting the library in place

`install.c` reads the new file back and compares it with what was written. It
signs the file with the firmware's own key function and SHA-1. Then it renames
the old library to `iTunesDB.rfs-old` and the new one to `iTunesDB`. The play
counts wait in `Play Counts.rfs-pending` until the new library is in place,
since it already holds them.

`library_recover` runs before each import. It ends or takes back an import that
was interrupted at any of these steps. The file names are those of Folder Sync
0.1. It changes nothing when play counts have lost their library.

`files.c` does this with the firmware's file calls. It never takes a failed
open for a missing file.

## After an eject

`folders.c` answers whether an import has work. The main module passes it every
disk command of a computer. After the eject it loads the saved tree and lists
the folders with a written block. It lists every folder when it is not certain:
after a restart, an unknown command, a changed disk layout or a damaged tree.
It finds changes that a computer made. A manual sync asks for every folder, so
that it also finds files that the iPod itself wrote.

An import commits the tree once the library is saved. A failed import does not,
so the next one finds the same changes.

## Host checks

`python3 check_tags.py` reads the test files of the importer and damaged copies.
`python3 check_writer.py` writes libraries, reads them back with its own parser
and fails each read and write once. `python3 check_order.py` compares the sorted
lists with Python's sort. `python3 check_install.py "$SDK"` stops and fails each
step of putting a library in place.
`python3 check_fat.py` compares the folder reader with volumes that mtools
wrote. `python3 check_tree.py` updates a tree across random changes and compares
it with a new one. Both need mtools and Python 3.10.
With the RVX SDK directory as an argument it also fails every allocation, read
and cache write once. `STEPS=300` makes more changes.

Run `python3 check.py` for AddressSanitizer and UndefinedBehaviorSanitizer.
Pass the pinned RVX SDK directory as `python3 check.py "$SDK"` to include
the device adapter tests with simulated cache and database failures.
Run `BENCH=1 python3 check.py` for median elapsed times including process
startup. The comparison covers database traversal and cache traversal only.

Build the inspection utility with
`cc -std=c11 -O2 catalog.c inspect.c -o /tmp/folder-inspect`.
Run `/tmp/folder-inspect iTunesDB "$(mktemp -d)" /path/to/volume`.
Reuse the same private directory to exercise the cache. The utility replaces
`catalog.fsi` in that directory. It identifies host files by device, inode,
size and change time. The optional volume argument checks existing locations
for missing files and size differences without following symbolic links.

## References

The implementation is original GPL-3.0-only code. No upstream source is
vendored in this directory.

- [iOpenPod chunk definitions](https://github.com/TheRealSavi/iOpenPod/tree/a03fa8d44f1d90c7281723aa54321c08608937fe/src/iPodDB/iTunesDB/shared/chunk_defs)
  document the on-disk fields for mhbd, mhsd, mhit and mhod (GPL v3).
- [PodBox tagcache](https://github.com/anthonyfletcher/podbox/blob/781a0dc75fce73542e9c727a2e1886151037d132/apps-ipod/database/tagcache.c)
  describes optional in-memory path indexing and disk lookup (GPL v2 or later).
