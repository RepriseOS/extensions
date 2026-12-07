# USB Debug

Debugs RepriseOS on a device over USB. While enabled, a plugged-in iPod keeps running, and the host can read and write memory, take screenshots, press buttons, profile, trace events, and trigger faults and resets.

Adds Settings > USB Debug, below Legal, with a Disk Mode row. Disk Mode is off by default, so a plugged-in iPod stays out of disk mode. With Disk Mode on, a connected computer mounts the iPod and can sync it. The choice is saved. `reprise debug disk-mode on|off` sets the same row from the computer.

The host side is `reprise debug`, described in the RepriseOS repository's [host tools](https://github.com/RepriseOS/repriseos/blob/main/host/README.md). The wire protocol, and the `MAILBOX=1` build for the emulator, are in [PROTOCOL.md](PROTOCOL.md). Never install the `MAILBOX=1` build on a device.

| | |
|---|---|
| Default | off |
| Memory | image only while idle; the profiler ring, the event log and capture buffers exist only while in use |
| Settings | Disk Mode and the FLUSH sequence number |
