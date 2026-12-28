# PodBox Arcade engine

Exact copies of files from [PodBox](https://github.com/anthonyfletcher/podbox) by Anthony Fletcher, at the commit in `../podbox.lock`. `../update.sh` takes them.

| Here | In PodBox |
|---|---|
| `games/`, `audio/` | `apps-ipod/games/`, `apps-ipod/audio/` |
| `fixedpoint/` | `lib/fixedpoint/`, from Rockbox |
| `fonts/LICENSE-world.txt` | `arcade/sdk/fonts/LICENSE-world.txt`, the licences of the fonts in `core_textfont.h` |

The code is under the GNU General Public License, version 2 or later. The font data in `games/arcade/core_textfont.h` is under the licences in `fonts/LICENSE-world.txt`. `../../credits.toml` names every holder.

Do not edit a file here. What the engine needs from RepriseOS is in the files of the parent folder.
