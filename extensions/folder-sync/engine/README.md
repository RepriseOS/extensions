# Folder Sync import

`sync.c` compares the library with the folders and writes a new library when
they differ. It reads the old library once, lists the folders that changed and
reads only new and changed files.

## Matching files and songs

`match.c` pairs files with the songs of the old library. A path matches without
regard to case or to how accents are spelled. A song whose file is gone can have
moved. It takes the file with the same name, size, time and parent folder, or
one with fewer of these in common, as long as only one song and one file fit. A
renamed file is found by its size and tags. Songs that look alike are never
paired, since their play counts would be mixed up.

A song stays when its file could be in a folder or a file that cannot be read.
Then the folders are not committed, so the next import looks again. An import
ends with an error when the Music folder is missing or has no songs left.

Songs without the mark of Folder Sync belong to another program and stay. When
that program dropped the marks, the last backup can prove which songs were ours.

## Covers

`covers.c` keeps ArtworkDB and the files with the pixels. A song shows the
picture inside it, or else `cover`, `folder`, `front` or `albumart` as JPEG or
PNG in its folder. A picture gets its ID when it is decoded, so the row of its
song is written once. Equal pictures share one ID. ArtworkDB is replaced after
the pixels and before the library, so a stop at any point leaves a pair that
fits.

`jpeg.c` decodes each block to the size that is needed. A cover of 1400 x 1400
pixels takes 76 KB of memory and one that was saved in several passes 820 KB.
`png.c` uses the zlib of the firmware. `scale.c` makes all sizes in one pass.

`art.c` decides which song needs which cover. A song without a cover yet is
read again when that failed before.

## Playlists

`lists.c` reads M3U files and makes a playlist from each folder below
`Playlists`. An entry can be relative, absolute, a Windows path or a file URL. A
playlist keeps its songs when its file cannot be read or none of its entries has
a song. Its ID holds a hash of its path. A stamp tells whether its file changed.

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

`hfs.c` lists the folders of an iPod that a Mac formatted. It asks the HFS+
driver of the firmware. All names are in one catalog there, so a write to the
catalog has every folder listed, and none otherwise.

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

`python3 check_picture.py "$SDK"` compares pictures of many kinds with
ImageMagick and reads damaged ones.

`python3 check_sync.py "$SDK"` imports real folders with the whole importer. It
fails each call once and ends the import at each step, and checks that no play
count is lost. After each import a second one that lists every folder has to
find nothing. `SCENARIOS=8 CYCLES=20` makes more random edits.

`python3 check_history.py "$SDK"` updates libraries of older releases and of
other programs. It also checks Sound Check, gapless playback, TV episodes,
little memory and the limits: 32,768 songs and 4,096 playlists.

## References

The implementation is original GPL-3.0-only code. No upstream source is
vendored in this directory.

- [iOpenPod chunk definitions](https://github.com/TheRealSavi/iOpenPod/tree/a03fa8d44f1d90c7281723aa54321c08608937fe/src/iPodDB/iTunesDB/shared/chunk_defs)
  document the on-disk fields for mhbd, mhsd, mhit and mhod (GPL v3).
- [PodBox tagcache](https://github.com/anthonyfletcher/podbox/blob/781a0dc75fce73542e9c727a2e1886151037d132/apps-ipod/database/tagcache.c)
  describes optional in-memory path indexing and disk lookup (GPL v2 or later).
