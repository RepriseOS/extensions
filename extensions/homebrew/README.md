# Homebrew

Based on [homebrew patch](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/homebrew.c), by lgreitis.

Lists apps and games from folders under `/Reprise/` and starts them without an Apple signature. A package is one `.eapp` file or a folder, built with the [eApp SDK](https://github.com/RepriseOS/eapp-sdk). It holds the program, a `Manifest.plist` and an icon.

It also plays [PodBox](https://github.com/anthonyfletcher/podbox) Arcade games. Each of those is one `.pbg` file.

| File or folder | Appears |
|---|---|
| `/Reprise/Games/<name>.eapp`, `/Reprise/Games/<id>/` or `/Reprise/Games/<name>.pbg` | Extras > Games, with the built-in games and those from iTunes |
| `/Reprise/Apps/<name>.eapp`, `/Reprise/Apps/<id>/` or `/Reprise/Apps/<name>.pbg` | Extras > Apps |

The id of a package folder is its name. An `.eapp` file has its id in its manifest, so you can rename the file. An id must not contain `\` or `:` or start with a dot. The one in an `.eapp` file has at most 63 bytes and no `&`. A package with the id of an iTunes game replaces that game in the list. Games from iTunes keep Apple's signature check.

An `.eapp` file is an uncompressed ZIP. A file made by packing the folder again, for example in Finder, is compressed and stays out of the list. With Logging on, the log names each file left out and the reason. When two files have the same id, the list shows the one whose file name comes first. A package folder comes before a file of the same id.

To add files to a game in an `.eapp` file, such as a WAD for Doom, put them in a folder named after its id beside it. The game finds them there.

A package's data is the same for both forms. It is in these folders:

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

Quit keeps the game as it is. A USB connection does the same, and closes a question the game has open. The next start asks whether to continue it or to start over. These games start anew:

- a game that plays songs of its own choice
- a game whose author turned this off
- a game that closed itself
- a game that uses the list of your songs, when Homebrew notices a change in that list. It compares the number of songs and a sample of them
- any game after an update of its `.pbg` file or of the player inside Homebrew

Music keeps playing during a game. A game can follow the beat, control playback, and pick songs from the library. Your own list comes back when the game ends. A game can also turn the music down for its own sounds and take its colours from the album cover.

To profile a cart, arm a CPU recording in Developer Tools and launch it during
the delay or while the recording is running. A cart launched without an armed
recorder uses the regular player callbacks.

The pause menu and the questions are in the language of the iPod where `arcade/text/` has a file for it: English and German so far. Other languages show English. The game's own texts stay as its author wrote them.

Saves, scores and settings are in `/Reprise/Data/Games/gamedata_RW/pbg-<number>/`, or under `Apps/appdata_RW/`. The number is the game's own, so renaming the file keeps them. A kept game is `resume.bin` in the same folder. It takes 512 KB per game. Homebrew keeps the pictures for the lists in `/Reprise/Cache/Extensions/homebrew/icons/`. It makes a missing picture again when the list opens.

To write your own game, use the [Arcade IDE](https://anthonyfletcher.github.io/podbox/ide/) in a browser. The [Arcade manual](https://github.com/anthonyfletcher/podbox/blob/master/arcade/manual/README.md) describes the language and every function.

These parts of PodBox's player are missing:

- Speech. A game that speaks plays without it.
- Adding songs to your list and the Sound Index.
- Japanese, Chinese and Korean letters.

## Lists

New games show up after the iPod leaves disk mode. Apps reads its folder each time it opens. Turning the extension off removes the Apps row, the packages and the `.pbg` games from both lists.

| | |
|---|---|
| Default | on |
| Memory | image, plus the list of packages while Games or Apps is open, and the list of files of the `.eapp` file started last |
| Settings | Logging, off by default |

## Build

The program that plays `.pbg` games is an eApp in `arcade/`. It is built with the eApp SDK and packed into the extension. `EAPP_SDK` names a checkout of [RepriseOS/eapp-sdk](https://github.com/RepriseOS/eapp-sdk) at the commit in `eapp-sdk.lock`. Without it, the build looks for `eapp-sdk` beside this repository.

`arcade/engine/` holds copies of PodBox's files. `arcade/update.sh` takes newer ones.

To translate the menus, copy `arcade/text/en.toml` to a file named after the language, such as `fr.toml`. The build checks the keys, the `%` fields and the letters.
