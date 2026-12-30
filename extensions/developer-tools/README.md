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

**Frame Time** shows eight seconds of UI work, newest at the right. Each column shows the slowest UI pass that produced a new picture in 100 ms, excluding the wait for the next tick. Idle intervals stay blank. MAX also includes passes without a new picture. The two guides mark 16.7 and 33.3 ms. Green fits the 60 FPS budget, amber exceeds it and red exceeds the 30 FPS budget. The graph tops out at 50 ms. Check MAX for longer stalls. A spike can explain a hitch during motion. It does not prove that the display dropped a frame.

With one group of figures the graph sits alongside it and combines pairs of columns. With both groups the graph sits above them. It can also appear alone.

The audio bar shows how much of the output ring is ready to play. More fill gives the decoder longer to catch up. Green means the mixer is reading music, grey means inactive. A red mark at the bottom signals a new underrun. A low bar alone does not mean a dropout.

## Record

Open Settings > Developer > Record. Duration and Delay open lists. Select a value or press Menu to keep the current one. Choose CPU, audio or both, then select Start. CPU includes frame timing. For a battery test, disconnect USB first. Timer shows the countdown and time remaining at the top left. Turn off Timer and Show Overlay to measure without drawing. Cancel during the delay or select Stop to finish early.

Last Recording shows the clock distribution, boost activity, slow frames, peak frame time, minimum buffer fill and underruns for the selected metrics. The clock bars use sample counts. Boost can overlap any level. An underrun is one whole output buffer filled with silence when the queue was empty. Several can occur together. The counter alone cannot tell you whether there was an audible interruption.

- **Memory** keeps the latest result until the next recording or restart. Reconnect USB and run `reprise debug recording --json` for the full recording.
- **Disk** also writes one JSON file per completed recording under `/Reprise/Data/Extensions/developer-tools/Recordings/`. Wait for Saved to Disk before connecting the iPod in Disk Mode. Send that file to a developer or run `reprise debug recording --file PATH` on a computer. If saving fails, the recording stays in memory.

Both exports include configuration, firmware and core identifiers, summary counts and a timeline. Each row covers the interval since the preceding sample. Stopping or reaching the time limit saves any partial interval. The UI task can miss ticks, so use the elapsed timestamps. FPS is a rolling estimate. Peak frame time measures work on passes with a picture update, and slow frames exceed 33.3 ms. CPU and audio state are sampled at the end of the interval. The iPod stores numeric layout IDs. When the SDK and core provide the optional screen lookup, exports include declared extension IDs as `package/screen`. Game samples can include the Games list title (up to eight distinct titles of 47 bytes each per recording) and, with CPU metrics, the latest game callback duration rounded up to 100 microseconds. The UI frame counters cannot measure game rendering. The host resolves known IDs from the matching firmware header and keeps unknown IDs available for lookup. Buttons, wheel motion and screen changes provide context for a spike. Brief inputs can be missed. The recording includes no menu contents or sound.

`reprise debug metrics --watch` reads all the figures without turning on the overlay. It loads the overlay module on demand. The timer stops within one update of the three-second timeout when no other tool needs it.

## USB Debug

Debugs RepriseOS on a device over USB. While Debugging is on, a plugged-in iPod keeps running, and the host can read and write memory, take screenshots, press buttons, profile, trace events, and trigger faults and resets.

Settings > Developer > USB Debug has the rows Debugging and Disk Mode. Debugging is off by default. With Debugging off, the iPod ignores `reprise debug`. A connected computer then mounts the iPod. The Disk Mode row shows only while Debugging is on.

Disk Mode is off by default. With Debugging on and Disk Mode off, a plugged-in iPod stays out of disk mode. With Disk Mode on, a connected computer mounts the iPod and can sync it. Both choices are saved. `reprise debug disk-mode on|off` sets Disk Mode from the computer. Debugging is set on the iPod only.

`reprise debug mount` mounts the iPod once, and `reprise debug unmount` ejects it. Disk Mode stays as it is, and Debugging goes on without a restart. `reprise debug install` copies the firmware, extensions and themes to the iPod.

The host side is `reprise debug`, described in the RepriseOS repository's [host tools](https://github.com/RepriseOS/repriseos/blob/main/host/README.md). The wire protocol, and the `MAILBOX=1` build for the emulator, are in [PROTOCOL.md](PROTOCOL.md). Never install the `MAILBOX=1` build on a device.

`reprise debug boot` has the boot times when Debugging was on at the last restart.

## Memory

A tool's code loads when you turn the tool on. It stays in memory until the next
restart. The recorder keeps the latest capture in memory so it can be read on
the iPod or exported later.

An instrumented eApp can provide a named section and a work count during CPU
recording. To sample Arcade, arm a CPU recording with enough delay to reach
the cart, then launch it. Arcade samples a subset of VM yields and reports the
innermost function number, the bytecode offset within it, and the native API
slot (-1 outside a native call). Short calls can finish without yielding.
The last location and section reported during the interval appear in JSON.
They may come from different frames and do not identify the cause of a spike.
Use the same cart build to look up function numbers. Each recording retains
up to 16 distinct section names.
