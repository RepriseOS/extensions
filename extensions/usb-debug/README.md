# USB Debug

Debugs RepriseOS on a device over USB. While Debugging is on, a plugged-in iPod keeps running, and the host can read and write memory, take screenshots, press buttons, profile, trace events, and trigger faults and resets.

Adds Settings > USB Debug, below Legal, with Debugging and Disk Mode rows. Debugging is off by default. With Debugging off, the iPod ignores `reprise debug`. A connected computer then mounts the iPod. The Disk Mode row shows only while Debugging is on.

Disk Mode is off by default. With Debugging on and Disk Mode off, a plugged-in iPod stays out of disk mode. With Disk Mode on, a connected computer mounts the iPod and can sync it. Both choices are saved. `reprise debug disk-mode on|off` sets Disk Mode from the computer. Debugging is set on the iPod only.

`reprise debug mount` mounts the iPod once, and `reprise debug unmount` ejects it. Disk Mode stays as it is, and Debugging goes on without a restart. `reprise debug install` copies the firmware, extensions and themes to the iPod.

The host side is `reprise debug`, described in the RepriseOS repository's [host tools](https://github.com/RepriseOS/repriseos/blob/main/host/README.md). The wire protocol, and the `MAILBOX=1` build for the emulator, are in [PROTOCOL.md](PROTOCOL.md). Never install the `MAILBOX=1` build on a device.

| | |
|---|---|
| Default | off |
| Memory | image only while idle; the profiler ring, the event log and capture buffers exist only while in use |
| Settings | Debugging, Disk Mode and the FLUSH sequence number |
