# Extension Info

Adds Extensions to Settings, after Legal. The list holds Usage, then a row for each category with an installed extension (Effects, Media, System, Other) and Libraries, each counting the extensions running in it.

A category lists its extensions by name with their state: "On" and the memory a running one holds, or what keeps it from running.

| State | Meaning |
|---|---|
| Conflict | another extension, or RepriseOS, holds a content folder or hook site it needs |
| Needs dsp | a library it requires is missing or failed to start |
| Needs a newer dsp | a library it requires lacks a function it imports |
| No memory | there was too little memory to load it |
| Site mismatch | a hook site differs on this firmware |
| Failed | any other load failure |

An extension's page shows its version, author, stability, note and description, the reason it fails to start, and rows for the libraries it uses (or, for a library, the extensions using it), its file and its memory now and at peak.

Files RepriseOS refused at boot are listed under Other by file name, with what to do about each:

| State | Meaning |
|---|---|
| Incompatible | packed for another RepriseOS version |
| Needs update | needs a newer RepriseOS |
| Unreadable | damaged, or a manifest RepriseOS refuses |
| Duplicate | an earlier file has the same id |

Usage shows the iPod's memory as library and system, playback cache, core, extensions and free, on the About screen's capacity bar.

On a RepriseOS without the `reprise` library's extension exports, the list reads "Update RepriseOS".

| | |
|---|---|
| Default | on |
| Memory | under 0.3 KB of image while its screens are closed; while they are open, the list module (about 10 KB) and the icons they show |
| Settings | none |
