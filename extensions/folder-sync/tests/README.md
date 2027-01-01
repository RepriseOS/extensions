# Folder Sync tests

`python3 run.py "$SDK"` runs all host checks. They need mtools, a C compiler
with sanitizers and Python 3.10. With ImageMagick they also compare pictures.

| Check | What it does |
|---|---|
| `check_sync.py` | Imports real folders with the whole importer. Fails each call once, ends the import at each step and checks that no play count is lost. Then makes random edits. `SCENARIOS=8 CYCLES=20` makes more. |
| `check_history.py` | Updates libraries of older releases and of other programs. Also checks Sound Check, gapless playback, TV episodes, little memory and the limits of 32,768 songs and 4,096 playlists. |
| `check_tags.py` | Reads the tags of many files and of damaged copies. |
| `check_writer.py` | Writes libraries, reads them back with its own parser and fails each read and write once. |
| `check_order.py` | Compares the sorted lists with Python's sort. |
| `check_install.py` | Stops and fails each step of putting a library in place. |
| `check_fat.py` | Compares the folder reader with volumes that mtools wrote. |
| `check_tree.py` | Updates a tree across random changes and compares it with a new one. Fails every allocation, read and cache write once, on FAT32 and HFS+. `STEPS=300` makes more changes. |
| `check_picture.py` | Compares pictures of many kinds with ImageMagick and reads damaged ones. |

`python3 emulator.py --image DISK --firmware reprise.bin --layout layout.h --rvx
folder-sync.rvx` times a first import, a sync without changes and one after a
small edit in the emulator. `DISK` is a FAT32 iPod image with songs in `Music`.
It is not changed. `--baseline` adds the times of another build. `IPODVM` is the
path of `ipodvm.py`.
