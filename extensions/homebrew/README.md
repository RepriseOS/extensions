# Homebrew

Based on [homebrew patch](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/homebrew.c), by lgreitis.

Lists apps and games from folders under `/Reprise/` and starts them without an Apple signature. A package is a folder with the program, a `Manifest.plist` and an icon, built with the [eApp SDK](https://github.com/RepriseOS/eapp-sdk).

It also plays [PodBox](https://github.com/anthonyfletcher/podbox) Arcade games. Each of those is one `.pbg` file.

| File or folder | Appears |
|---|---|
| `/Reprise/Games/<id>/` or `/Reprise/Games/<name>.pbg` | Extras > Games, with the built-in games and those from iTunes |
| `/Reprise/Apps/<id>/` or `/Reprise/Apps/<name>.pbg` | Extras > Apps |

The id of a package is one folder name. It must not contain `\` or `:` or start with a dot. A package with the id of an iTunes game replaces that game in the list. Games from iTunes keep Apple's signature check.

Packages keep their data in these folders:

| Apple's folder | Game | App |
|---|---|---|
| `iPod_Control/gamedata_RW/<id>/` | `/Reprise/Data/Games/gamedata_RW/<id>/` | `/Reprise/Data/Apps/appdata_RW/<id>/` |
| `iPod_Control/gamestats_WO/<id>/` | `/Reprise/Data/Games/gamestats_WO/<id>/` | `/Reprise/Data/Apps/appstats_WO/<id>/` |
| `iPod_Control/gamedata_ShareRW/` | `/Reprise/Data/Games/gamedata_ShareRW/` | `/Reprise/Data/Apps/appdata_ShareRW/` |

## PodBox Arcade games

The list shows the name and the logo stored in the `.pbg` file. Files in subfolders are left out. When two files hold the same game, the list shows the one whose file name comes first.

| Button | In a game |
|---|---|
| Hold Menu for a second | the pause menu, with the game's settings, scores and help, music controls, Restart and Quit |
| Menu | asks whether to quit, unless the game uses the button |
| Hold switch | pauses the game |

Music keeps playing during a game. A game can follow the beat, control playback, and pick songs from the library. Your own list comes back when the game ends.

Saves, scores and settings are in `/Reprise/Data/Games/gamedata_RW/pbg-<number>/`, or under `Apps/appdata_RW/`. The number is the game's own, so renaming the file keeps them. Homebrew keeps the pictures for the lists in `/Reprise/Data/Extensions/homebrew/icons/`.

To write your own game, use the [Arcade IDE](https://anthonyfletcher.github.io/podbox/ide/) in a browser. The [Arcade manual](https://github.com/anthonyfletcher/podbox/blob/master/arcade/manual/README.md) describes the language and every function.

These parts of PodBox's player are missing:

- Speech. A game that speaks plays without it.
- Going on with a game after Quit. Scores and saves are kept.
- Turning the music down for a game's sounds, adding songs to your list, and the Sound Index.

## Lists

New games show up after the iPod leaves disk mode. Apps reads its folder each time it opens. Turning the extension off removes the Apps row, the packages and the `.pbg` games from both lists.

| | |
|---|---|
| Default | on |
| Memory | image, plus the list of packages while Games or Apps is open |
| Settings | none |

## Build

The program that plays `.pbg` games is an eApp in `arcade/`. It is built with the eApp SDK and packed into the extension. `EAPP_SDK` names a checkout of [RepriseOS/eapp-sdk](https://github.com/RepriseOS/eapp-sdk) at the commit in `eapp-sdk.lock`. Without it, the build looks for `eapp-sdk` beside this repository.

`arcade/engine/` holds copies of PodBox's files. `arcade/update.sh` takes newer ones.
