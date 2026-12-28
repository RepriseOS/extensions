# Extensions

Adds Extensions to Settings, after Legal. The list starts with Usage. A row follows for each category with an installed extension (Effects, Media, Codecs, Display, System, Other) and for Libraries. A category this version does not know is listed under Other. Each row counts the extensions running in it.

A category lists its extensions by name with their state. A running extension shows "On" and its memory. An unused library shows "Off" when the core leaves it unloaded. A failed extension shows why it is off.

| State | Meaning |
|---|---|
| Conflict | another extension, or RepriseOS, holds a content folder or hook site it needs |
| Needs dsp | a library it requires is missing or failed to start |
| Needs a newer dsp | a library it requires lacks a function it uses |
| No memory | there was too little memory to load it |
| Site mismatch | a hook site differs on this firmware |
| Failed | any other load failure |

An extension's page shows its version, author, stability, note and description. It also shows why it fails to start, the libraries it uses, its file, and its current and peak memory. A library's page lists the running extensions that use it.

Select **Enabled** to change whether an extension starts at the next boot. Choose **Restart Now** to apply all changes, or **Later** to keep using the current session. Until the iPod restarts, the extension's row shows On after restart or Off after restart. Extensions itself and the libraries have no startup switch.

An extension with a Logging switch shows it beside Enabled. An extension with a Smooth Motion switch shows it above them. Smooth Motion makes the extension's animations smoother and uses more battery while its screen is open. It needs Firmware Fixes. Use the wheel to select a switch. Logging and Smooth Motion change immediately.

Files RepriseOS refused at boot are listed under Other by file name:

| State | Meaning |
|---|---|
| Incompatible | packed for another RepriseOS version |
| Needs update | needs a newer RepriseOS |
| Unreadable | damaged, or a manifest RepriseOS refuses |
| Duplicate | an earlier file has the same id |

Settings > About shows the number of installed extensions on its second page, under Contacts. It is the number under Extensions in Settings. It includes libraries and files RepriseOS refused at boot. It needs RVX API 2.45.

Usage shows the iPod's memory as library and system, playback cache, core, extensions and free, on the About screen's capacity bar.

| | |
|---|---|
| Default | on |
| Memory | under 0.3 KB while its screens are closed; about 10 KB plus the icons shown while they are open |
| Settings | RepriseOS keeps the startup choices in `/Reprise/Data/Core/Extensions`. |
