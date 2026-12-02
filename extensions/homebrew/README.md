# Homebrew

Based on the RepriseOS core's [homebrew patch](https://github.com/RepriseOS/repriseos/blob/b9b1c62/payload/homebrew.c), by lgreitis.

Lists apps and games from folders under `/Reprise/` and starts them without an Apple signature. A package is a folder with the program, a `Manifest.plist` and an icon, built with the [eApp SDK](https://github.com/RepriseOS/repriseos/tree/main/eapp-sdk).

| Folder | Appears |
|---|---|
| `/Reprise/Games/<id>/` | Extras > Games, with the built-in games and those from iTunes |
| `/Reprise/Apps/<id>/` | Extras > Apps |

The id is one folder name. It must not contain `\` or `:` or start with a dot. A package with the id of an iTunes game replaces that game in the list. Games from iTunes keep Apple's signature check.

Packages keep their data in these folders:

| Apple's folder | Game | App |
|---|---|---|
| `iPod_Control/gamedata_RW/<id>/` | `/Reprise/Data/Games/gamedata_RW/<id>/` | `/Reprise/Data/Apps/appdata_RW/<id>/` |
| `iPod_Control/gamestats_WO/<id>/` | `/Reprise/Data/Games/gamestats_WO/<id>/` | `/Reprise/Data/Apps/appstats_WO/<id>/` |
| `iPod_Control/gamedata_ShareRW/` | `/Reprise/Data/Games/gamedata_ShareRW/` | `/Reprise/Data/Apps/appdata_ShareRW/` |

New games show up after the iPod leaves disk mode. Apps reads its folder each time it opens. Turning the extension off removes the Apps row and the packages from both lists.

| | |
|---|---|
| Default | on |
| Memory | image only, plus the list of packages while Games or Apps is open |
| Settings | none |
