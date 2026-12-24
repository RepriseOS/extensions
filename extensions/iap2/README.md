# iAP2 Accessories

Adapted from [RevisionOS Car Audio](https://github.com/aurelian-th/ipod-things/tree/e2ced6cea025851b2c60f1535ee9a073a1b41b94/source/firmware/extensions/iap2) by 0xAu, which builds on [PodBox](https://github.com/anthonyfletcher/podbox) by AnthonyF. The tests replay a car's opening from [ipod-car-mode](https://github.com/itstabish/ipod-car-mode) by itstabish. Podcasts and audiobooks follow research by JoshuaMunoz in [RepriseOS discussion #209](https://github.com/RepriseOS/repriseos/discussions/209).

Connects the iPod to accessories that speak iAP2 over USB, the protocol of current iPhones: car stereos, home receivers and docks. The accessory plays the iPod's music as digital audio. It shows the track, artist, album, position and cover art. Its buttons, such as a car's steering wheel buttons, play, pause and skip. It browses the library and the playlists and plays what the listener picks there. Podcasts and audiobooks show as such.

The iPod picks the protocol on each plug-in:

- An accessory that asks for iAP2 gets iAP2.
- An accessory that asks for iAP2 and then stalls gets iAP1 after a short reconnect. The stall is a missing reply, authentication or identification.
- An accessory that speaks only iAP1 gets Apple's iAP1, as without the extension.
- A computer mounts the iPod and syncs as usual.

When an accessory sends nothing the iPod understands, the iPod shows "Accessory Not Connected" once per plug-in. Don't Show Again turns the dialog off until Reset All Settings.

The log in `/Reprise/Logs/iap2/` names the protocol and the accessory of each connection. For an accessory that stalled or stayed silent, it also holds the connection's trace: USB events, the iAP2 packets and messages, and the step that failed. The Logging switch on the extension's page in Settings > Extensions turns the log off.

The USB device descriptor reports USB 2.10 with a BOS descriptor, as Mercedes head units expect. Vendor request 0x53 is answered, as UConnect head units expect.

## Limits

- The accessory lists at most 32 playlists.
- A play request from the accessory plays at most 512 tracks.
- The queue the accessory shows holds at most 256 tracks.
- A cover larger than 512 KiB is left out.

| | |
|---|---|
| Default | off |
| Memory | 74 KiB image and state; the core's accessory buffers, 20.5 KiB, from the first plug-in until restart; library and cover buffers while a car is connected |
| Settings | Logging |
