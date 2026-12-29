# Developer Tools

Adds Settings > Developer, below Legal, with tools for people who write extensions. Each tool is off by default.

## Overlay

Shows live figures in a see-through strip at the bottom of the screen.

Settings > Developer > Overlay has three switches. **Show Overlay** is off by default. **Performance** and **Memory** each add a group of figures. A change shows within half a second.

| Performance | |
|---|---|
| `FPS` | new pictures per second over the last second |
| `MAX` | the longest pass of the menu loop in the last two seconds, in milliseconds. A pass draws the screen and handles input |
| `CPU` | processor load. It is relative to the current clock |
| `MHZ` | the processor clock |

| Memory | |
|---|---|
| `FREE` | free memory in KB |
| `BLOCK` | the largest free block in KB. A single allocation can be at most this large |
| `EXT` | memory the extensions have allocated, in KB |

The figures update twice a second. `FPS` and `MAX` leave out the strip's own work.

The strip covers the lowest 25 lines of the screen. The screen below it shows through.

## USB Debug

Debugs RepriseOS on a device over USB. While Debugging is on, a plugged-in iPod keeps running, and the host can read and write memory, take screenshots, press buttons, profile, trace events, and trigger faults and resets.

Settings > Developer > USB Debug has the rows Debugging and Disk Mode. Debugging is off by default. With Debugging off, the iPod ignores `reprise debug`. A connected computer then mounts the iPod. The Disk Mode row shows only while Debugging is on.

Disk Mode is off by default. With Debugging on and Disk Mode off, a plugged-in iPod stays out of disk mode. With Disk Mode on, a connected computer mounts the iPod and can sync it. Both choices are saved. `reprise debug disk-mode on|off` sets Disk Mode from the computer. Debugging is set on the iPod only.

`reprise debug mount` mounts the iPod once, and `reprise debug unmount` ejects it. Disk Mode stays as it is, and Debugging goes on without a restart. `reprise debug install` copies the firmware, extensions and themes to the iPod.

The host side is `reprise debug`, described in the RepriseOS repository's [host tools](https://github.com/RepriseOS/repriseos/blob/main/host/README.md). The wire protocol, and the `MAILBOX=1` build for the emulator, are in [PROTOCOL.md](PROTOCOL.md). Never install the `MAILBOX=1` build on a device.

`reprise debug boot` has the boot times when Debugging was on at the last restart.

## Memory

A tool's code loads when you turn the tool on. It stays in memory until the next restart. The profiler ring, the event log and the capture buffers exist only while in use.
