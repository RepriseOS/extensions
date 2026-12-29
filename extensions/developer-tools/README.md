# Developer Tools

Adds Settings > Developer, below Legal, with tools for people who write extensions. Each tool is off by default.

## Overlay

Shows live figures in a see-through strip at the bottom of the screen.

In Settings > Developer > Overlay, turn on **Show Overlay**. The four switches below it work independently. **Performance** and **Memory** each add a group of figures. **Audio Buffer** adds a vertical bar at the top right. It fills from the bottom as audio queues for output.

| Performance | |
|---|---|
| `FPS` | estimated picture updates per second from LCD layer commits grouped within 5 ms, excluding the overlay |
| `MAX` | the longest pass of the menu loop in the last two seconds, in milliseconds. A pass draws the screen and handles input |
| `CPU` | processor load. It is relative to the current clock |
| `MHZ` | the processor clock |

| Memory | |
|---|---|
| `FREE` | free memory in KB |
| `BLOCK` | the largest free block in KB. A single allocation can be at most this large |
| `EXT` | memory the extensions have allocated, in KB |

`FPS` and `MAX` leave out the strip's own work.

**Frame Time** shows eight seconds of UI work, newest at the right. Each column shows the slowest completed UI pass in 100 ms, excluding the wait for the next tick. The two guides mark 16.7 and 33.3 ms. Green fits the 60 FPS budget, amber exceeds it and red exceeds the 30 FPS budget. The graph tops out at 50 ms. Check MAX for longer stalls. A spike can explain a hitch during motion. It does not prove that the display dropped a frame.

With one group of figures the graph sits alongside it and combines pairs of columns. With both groups the graph sits above them. It can also appear alone.

The audio bar shows how much of the output ring is ready to play. More fill gives the decoder longer to catch up. Green means the mixer is reading music, grey means inactive. A red mark at the bottom signals a new underrun. A low bar alone does not mean a dropout.

## Record 60s

Select Settings > Developer > Record 60s on battery power. After five seconds the UI timer samples CPU speed, boost and audio for one minute. Leave Show Overlay off to avoid drawing during the test. The preview shows the share of samples at the fastest level and the underrun count. Connect USB and run `reprise debug recording` for the level counts and minimum sampled buffer fill. A new recording replaces the previous one. Restarting clears it.

`reprise debug metrics --watch` reads all the figures without turning on the overlay. It loads the overlay module on demand. The timer stops within one update of the three-second timeout when no other tool needs it.

## USB Debug

Debugs RepriseOS on a device over USB. While Debugging is on, a plugged-in iPod keeps running, and the host can read and write memory, take screenshots, press buttons, profile, trace events, and trigger faults and resets.

Settings > Developer > USB Debug has the rows Debugging and Disk Mode. Debugging is off by default. With Debugging off, the iPod ignores `reprise debug`. A connected computer then mounts the iPod. The Disk Mode row shows only while Debugging is on.

Disk Mode is off by default. With Debugging on and Disk Mode off, a plugged-in iPod stays out of disk mode. With Disk Mode on, a connected computer mounts the iPod and can sync it. Both choices are saved. `reprise debug disk-mode on|off` sets Disk Mode from the computer. Debugging is set on the iPod only.

`reprise debug mount` mounts the iPod once, and `reprise debug unmount` ejects it. Disk Mode stays as it is, and Debugging goes on without a restart. `reprise debug install` copies the firmware, extensions and themes to the iPod.

The host side is `reprise debug`, described in the RepriseOS repository's [host tools](https://github.com/RepriseOS/repriseos/blob/main/host/README.md). The wire protocol, and the `MAILBOX=1` build for the emulator, are in [PROTOCOL.md](PROTOCOL.md). Never install the `MAILBOX=1` build on a device.

`reprise debug boot` has the boot times when Debugging was on at the last restart.

## Memory

A tool's code loads when you turn the tool on. It stays in memory until the next restart. The profiler ring, the event log and the capture buffers exist only while in use.
