# Testing iAP2 Accessories

A test in a car, a home receiver or a dock shows which accessories work. A parked car with its audio system on is enough.

## What you need

- An iPod classic with RepriseOS and RVX API 2.36 or later.
- Two copies of one song, one at a sample rate of 22.05 kHz and one at 32 kHz. [FFmpeg](https://ffmpeg.org) makes them:
  - `ffmpeg -i song.mp3 -ar 22050 -metadata title="Song 22.05 kHz" song-22.mp3`
  - `ffmpeg -i song.mp3 -ar 32000 -metadata title="Song 32 kHz" song-32.mp3`
- The accessory, with a USB port that plays music from a phone.
- A 30-pin to USB cable. Apple's cable is best. Note any adapter or hub.
- On the iPod:
  - A playlist.
  - An album whose songs have track numbers.
  - Songs with cover art.
  - A podcast and an audiobook.

## Set up

1. Add the two copies of the song to the music library on the computer and sync the iPod.
2. Connect the iPod to a computer and open RepriseOS Installer.
3. Choose **Manage extensions**, install iAP2 Accessories, then choose **Restart iPod**.
4. On the iPod, open Settings > Extensions > iAP2 Accessories and check that Logging is on.
5. Set the iPod's clock in Settings > Date & Time. The log uses it.
6. Delete the folder `Reprise/Logs/iap2` on the iPod, so the logs hold only this test.

During the tests, note the time on the iPod's clock whenever something goes wrong.

## Tests

| # | Do | Expected |
|---|---|---|
| 1 | Start the car. Play a song on the iPod, then plug it in. | The car offers the iPod or USB as a source within 10 seconds. The song plays through the car's speakers. |
| 2 | Look at the car's screen. | Title, artist, album, elapsed time and cover art of the song. |
| 3 | Press Play/Pause, Next and Previous on the steering wheel and on the car's screen. Hold Next and Previous. | Each press works once. Holding fast-forwards and rewinds. |
| 4 | Pause and skip on the iPod. | The car's screen follows. |
| 5 | In the car's music browser, open Songs, Artists, Albums, Genres and Playlists. | Each list shows the iPod's music. |
| 6 | Pick the fifth song of an album in the car. | The fifth song plays, then the album goes on in track order. |
| 7 | Play a playlist, a podcast and an audiobook from the car. | Each plays. The car shows podcasts and audiobooks as such, when it has those categories. |
| 8 | Open the queue or Up Next in the car, when it has one. | The songs that come next. |
| 9 | Change shuffle and repeat in the car. | The iPod's Now Playing screen follows. |
| 10 | Play the 22.05 kHz and the 32 kHz copy of the song. | Both play at the right pitch and speed, as on the iPod's headphones. |
| 11 | Unplug the iPod for 10 seconds, then plug it in again. | The car connects again and plays. |
| 12 | With the iPod plugged in, turn the car off and on again. | The car connects again and plays. |
| 13 | Restart the iPod (hold Menu and Select), plug it in without playing, then press Play in the car. | Music starts. |
| 14 | Leave music playing for 30 minutes. | No dropouts, skips or disconnects. |
| 15 | Look for a battery level for the iPod in the car. | The iPod's level, when the car shows one. |
| 16 | Connect the iPod to a computer. | It mounts and syncs as usual. |

When the iPod shows "Accessory Not Connected", choose Close and note the time. Then try the remaining tests.

When the iPod shows "Connected" or "OK to Disconnect" in the car, the car opened it as a disk. Wait 30 seconds and unplug the iPod. When the main menu is back, wait 10 seconds. The log then holds the car's USB requests.

When the car does not connect and the iPod shows nothing, wait 30 seconds and unplug it. Wait 10 seconds before you plug it in again.

## What to send

- The make, model, year and region of the car, and the head unit's name and software version from its settings.
- The cable, any adapter or hub, and which USB port you used.
- Whether the car played this iPod before the test, and whether it supports iPhones over USB or CarPlay.
- The table with each test's result: works, fails or partly works, with the times you noted.
- Every file in `Reprise/Logs/iap2` on the iPod.
- Photos or a video of the car's screen for anything that looks wrong.
