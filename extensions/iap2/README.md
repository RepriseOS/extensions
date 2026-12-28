# iAP2 Accessories

Adapted from [RevisionOS Car Audio](https://github.com/aurelian-th/ipod-things/tree/e2ced6cea025851b2c60f1535ee9a073a1b41b94/source/firmware/extensions/iap2) by 0xAu, which builds on [PodBox](https://github.com/anthonyfletcher/podbox) by AnthonyF. The link and session follow later PodBox fixes, two of them from [RockWheel](https://github.com/ssarkisy/RockWheel) by ssarkisy. The tests replay a car's opening from [ipod-car-mode](https://github.com/itstabish/ipod-car-mode) by itstabish. Podcasts and audiobooks follow research by JoshuaMunoz in [RepriseOS discussion #209](https://github.com/RepriseOS/repriseos/discussions/209).

Connects the iPod to accessories that speak iAP2 over USB, the protocol of current iPhones: car stereos, home receivers and docks. The accessory plays the iPod's music as digital audio. It shows the track, artist, album, position and cover art. Its buttons, such as a car's steering wheel buttons, play, pause and skip. Play with no song loaded plays all songs. It browses the library and the playlists and plays what the listener picks there. It shows the songs the iPod plays next. An album plays in disc and track order. Podcasts and audiobooks show as such.

The iPod picks the protocol on each plug-in:

- An accessory that asks for iAP2 gets iAP2. With under 22 KiB of free memory it gets Apple's iAP1.
- An accessory that asks for iAP2 and then stalls gets Apple's iAP1. The stall is a missing reply, authentication or identification. An accessory that starts over twice before it identifies itself has stalled too. So has one that stops reading before it identifies itself or in the 3 seconds after, unless its USB audio has started. To switch, the iPod restarts its USB connection for half a second. The cable stays plugged in. The accessory gets iAP1 until it is unplugged.
- An accessory that ran iAP2 for 10 seconds and then stalls gets iAP2 again. The iPod restarts its USB connection. An accessory that repeats its packets for 8 seconds and acknowledges none of the iPod's has stalled too. After two restarts that do not lead to another 10 seconds of iAP2, the accessory gets iAP1.
- An accessory that speaks only iAP1 gets Apple's iAP1, as without the extension.
- A car that opens the iPod as a disk and then asks for a phone, as UConnect head units do, gets the iPod without the disk. The iPod restarts its USB connection for half a second. The disk is back at the next plug-in.
- A computer mounts the iPod and syncs as usual. The iPod shows the disk screen once the computer uses the disk.

When an accessory sends nothing the iPod understands, the iPod shows "Accessory Not Connected" once per plug-in. Don't Show turns the dialog off until Reset All Settings.

The log in `/Reprise/Logs/iap2/` names the protocol of each connection. When an iAP2 connection ends, the log holds a report and the connection's trace. The report names the accessory and lists what the link, the session, the audio and USB did. For a lost link it names the last packets that arrived. The trace lists the USB events and the iAP2 packets and messages, each with the iPod's time of day. It holds the first 192 and the last 320 events of a connection. For an accessory that stalled or stayed silent, the log holds the trace and the step that failed. It also holds the first 48 USB requests of the plug-in, which show how a car opened the iPod. Every plug-in that ends without iAP leaves these requests in the log, a computer's included. The Logging switch on the extension's page in Settings > Extensions turns the log off.

The USB device descriptor reports USB 2.10 with a BOS descriptor, as Mercedes head units expect. Vendor request 0x53 is answered with four zero bytes, as UConnect head units expect.

## Limits

- The accessory lists at most 96 playlists.
- A list holds at most 16,384 songs. This covers an album, an artist, a genre, a composer, all songs, a playlist and the queue the accessory shows.
- The songs the accessory picks stop at about 8,180, the most one request holds.
- A list past 512 songs needs 1 MiB of free memory to spare. With less, it is cut short and keeps the song the accessory picked. An album cut short plays from the start of its list.
- A queue past these limits reaches the accessory without its song list.
- With under 128 KiB free, the songs the accessory picks stop at 494 and play from the first.
- The iPod plays every song at a sample rate the accessory lists. An accessory that lists none and stays at its own rate gets about 3 seconds of silence once, then the iPod plays at that rate.
- The cover is the JPEG in the song file, up to 512 KiB. Other covers, PNG and larger ones among them, come from the iPod's artwork database at up to 320 × 320 pixels.

| | |
|---|---|
| Default | off |
| Memory | 52 KiB image and state; 22 KiB more from the start of a connection until 5 seconds after it is unplugged; the core's accessory buffers, 20.5 KiB, from the first plug-in until restart; library and cover buffers while a car is connected |
| Settings | Logging |
