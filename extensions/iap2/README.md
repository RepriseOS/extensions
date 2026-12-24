# iAP2 Accessories

Adapted from [RevisionOS Car Audio](https://github.com/aurelian-th/ipod-things/tree/e2ced6cea025851b2c60f1535ee9a073a1b41b94/source/firmware/extensions/iap2) by 0xAu, which builds on [PodBox](https://github.com/anthonyfletcher/podbox) by AnthonyF. The link and session follow later PodBox fixes, two of them from [RockWheel](https://github.com/ssarkisy/RockWheel) by ssarkisy. The tests replay a car's opening from [ipod-car-mode](https://github.com/itstabish/ipod-car-mode) by itstabish. Podcasts and audiobooks follow research by JoshuaMunoz in [RepriseOS discussion #209](https://github.com/RepriseOS/repriseos/discussions/209).

Connects the iPod to accessories that speak iAP2 over USB, the protocol of current iPhones: car stereos, home receivers and docks. The accessory plays the iPod's music as digital audio. It shows the track, artist, album, position and cover art. Its buttons, such as a car's steering wheel buttons, play, pause and skip. Play with no song loaded plays all songs. It browses the library and the playlists and plays what the listener picks there. An album plays in disc and track order. Podcasts and audiobooks show as such.

The iPod picks the protocol on each plug-in:

- An accessory that asks for iAP2 gets iAP2.
- An accessory that asks for iAP2 and then stalls gets Apple's iAP1. The stall is a missing reply, authentication or identification. To switch, the iPod restarts its USB connection for half a second. The cable stays plugged in.
- An accessory that speaks only iAP1 gets Apple's iAP1, as without the extension.
- A computer mounts the iPod and syncs as usual.

When an accessory sends nothing the iPod understands, the iPod shows "Accessory Not Connected" once per plug-in. Don't Show Again turns the dialog off until Reset All Settings.

The log in `/Reprise/Logs/iap2/` names the protocol of each connection. When an iAP2 connection ends, the log holds a report and the connection's trace. The report names the accessory and lists what the link, the session, the audio and USB did. The trace lists the USB events and the iAP2 packets and messages, each with the iPod's time of day. It holds the first 192 and the last 320 events of a connection. For an accessory that stalled or stayed silent, the log holds the trace and the step that failed. The Logging switch on the extension's page in Settings > Extensions turns the log off.

The USB device descriptor reports USB 2.10 with a BOS descriptor, as Mercedes head units expect. Vendor request 0x53 is answered, as UConnect head units expect.

## Limits

- The accessory lists at most 32 playlists.
- A list of songs the accessory picks plays at most 256 of them.
- An album, artist, genre, composer or all songs plays at most 512 songs.
- The accessory shows the queue while it holds at most 256 songs.
- The cover is the JPEG in the song file, up to 512 KiB. PNG covers are left out.

| | |
|---|---|
| Default | off |
| Memory | 80 KiB image and state; the core's accessory buffers, 20.5 KiB, from the first plug-in until restart; library and cover buffers while a car is connected |
| Settings | Logging |
