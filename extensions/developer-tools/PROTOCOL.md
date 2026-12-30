# USB Debug protocol

Vendor control requests to the device (IN bmRequestType 0xC0, OUT 0x40), all little-endian. Other requests go to Apple's handlers. While Debugging is off in Settings > Developer > USB Debug, every request goes to Apple's handlers. Invalid arguments stall, as does an IN request with wLength above 4096. Apple sends no zero-length packet, so a reply shorter than wLength may end with 4 bytes of padding to avoid ending on a packet boundary.

## Requests

| bRequest | Dir | wValue / wIndex | Data |
|---|---|---|---|
| 0xD0 INFO | IN | 0 / 0 | 64 B, see below |
| 0xD1 READ | IN | address low / high | up to 4096 B from DRAM, IRAM or the display pipe's registers (whole words) |
| 0xD2 SET_ADDRESS | OUT | address low / high | |
| 0xD3 WRITE32 | OUT | value low / high | writes the word at the address, which then advances by 4; aligned DRAM or IRAM only |
| 0xD4 INPUT | OUT | kind / argument | 1 buttons (WheelButton mask), 2 touch (wheel position 0..95), 3 lift. One step per request; the host waits between steps |
| 0xD5 PROFILE | OUT | rate Hz / ring entries | starts PC sampling; 0 / 0 stops and frees the ring |
| 0xD6 SAMPLES | IN | 0 / 0 | {count, dropped since the last drain}, then count × {pc, lr, µs} |
| 0xD7 SCREEN | OUT | 0 / 0 | captures every string drawn in the next full redraw, the text of scrolling (marquee) rows included |
| 0xD8 SCREEN_DATA | IN | 0 / 0 | header {"RVSC", status (0 pending, 1 ready), count u16, bytes u32}, then records {top, left, bottom, right i16, colour u32, view vtable u32, length u8, UTF-8 text} padded to 4 bytes; reading a ready capture frees it |
| 0xD9 CLOCK | IN | 0 / 0 | µs u32 from Apple's microsecond counter, which starts with OSOS (not at reset) and wraps after 71.6 minutes |
| 0xDA BOOT | IN | 0 / 0 | µs when the USB Debug tool started, at the first main menu (the first layout shown without an animation, 0 when that was another layout) and at the first UI timer tick after the start; the FLUSH sequence number at the start and the last one written. The times are 0 when Debugging was off at the last restart |
| 0xDB HEAP_WATCH | OUT | period ms / 0 | samples Apple's free heap bytes on a UI timer from now on; 0 stops |
| 0xDC HEAP_STATS | IN | 0 / 0 | {samples, latest, minimum, maximum free bytes, heap total} |
| 0xDD STACK | IN | 0 or 1 / 0 | {UI stack base, size, top of the filled part, lowest word that changed}; the stack is filled with a pattern from its base to 512 bytes below the stack pointer when Debugging is first turned on after a restart, or during the restart when it was already on, and 1 refills it at the next UI timer tick after replying. Stalls when the tool did not start on the UI stack |
| 0xDE FAULT | OUT | kind / 0 | at the next UI timer tick: 1 undefined instruction, 2 Runtime_Abort, 3 data abort (a read of MMU_UNMAPPED_ADDRESS) |
| 0xDF RESET | OUT | 0 / 0 | warm reset (WarmBootMode_None) about 50 ms after the reply |
| 0xE0 FLUSH | OUT | mode / delay | at the next UI timer tick, stores the next sequence number and flushes the settings. Mode 1 then resets: `delay` × 100 µs after the flush began (from an IRQ, so possibly during the write), or as soon as it returns when `delay` is 0 |
| 0xE1 TIME_SITE | OUT | site id low / high | at the next UI timer tick, puts a timing filter in front of every handler on the core site (RV_SITE_* id), up to 8 sites; 0 removes them all. A site that takes no filter, or whose exclusive handler is bound, is not timed. `IRQ_Dispatch_entry` is not timed |
| 0xE2 TIMINGS | IN | 0 / 0 | {count}, then count × {site id, calls, total, minimum, maximum µs} |
| 0xE3 EVENTS | OUT | ring entries / 0 | at the next UI timer tick, starts the event log; 0 stops and frees it |
| 0xE4 EVENT_LOG | IN | 0 / 0 | {count, dropped since the last drain}, then count × {µs, kind, argument}: the core's rv_trace_kind events, 0x100 disk controller powered (argument 1) or off (0), 0x101 the audio output queue's underrun count changed (argument the count; one per output buffer filled with silence). The disk and underrun state is polled every 50 ms; a powered controller does not mean a spinning disk |
| 0xE5 HOLD | OUT | state / 0 | at the next UI timer tick: 1 locked, 2 unlocked, 0 back to the switch. Buttons and the lock icon follow; wheel motion does not read the switch and keeps scrolling |
| 0xE6 EXTENSION | OUT | 1 on, 0 off / 0 | at the next UI timer tick, asks the core to turn on or off the extension whose id the host wrote into the 32-byte buffer INFO names. RepriseOS turns extensions on and off only at boot and answers RV_UNSUPPORTED (8). Stalls while one is pending |
| 0xE7 EXTENSION_RESULT | IN | 0 / 0 | {state (0 none, 1 pending, 2 done), rv_result} |
| 0xE8 DISK_MODE | OUT | 2 once, 1 on, 0 off / 0 | at the next UI timer tick. 1 and 0 set Disk Mode as Settings > Developer > USB Debug does. While on, a connected computer can mount the iPod. 2 lets a computer mount the iPod once and leaves the setting alone. It ends with the eject, or after 30 s without a computer. 1 and 2 offer the disk to a computer that is already connected. 0 during a mount takes effect after the eject. The setting is saved as soon as the iPod has its disk |

INFO: "RVUD", protocol version u16 (2), pad, firmware id, core build, maximum transfer, display pipe base, Apple heap total and free bytes, address of the core's extension list head, u16 offsets of next, owner, file (the extension id), live, peak and failure in a core extension record, the clock rate in Hz, the address of EXTENSION's name buffer, then flags. Bit 0 is set while Developer Tools does not keep the disk on the iPod: Disk Mode is on, a one-time mount is open, a computer has the disk, or another extension holds the disk. Bit 1 is set while a one-time mount is open. Bit 2 is set while a computer has the disk and until the iPod has loaded its library after the eject. Bit 3 is set by versions that report bits 1 and 2. Bit 4 advertises completed recording pages.

### Performance requests

Both IN requests require the exact byte count. Fields are little-endian u32 values.

* 0xE9 METRICS (60 bytes) returns sample time in µs, FPS, longest UI pass in µs, CPU percent, MHz, heap free bytes, largest block bytes, extension bytes, committed audio bytes, ring capacity, cumulative underruns, CPU request mask, boost, governor level and output Hz. Time zero means pending. Each read asks the UI task to keep sampling every 500 ms for three seconds. No display layer is needed.
* 0xEA RECORDING (value 0, 36 bytes) returns state (0 idle, 1 waiting, 2 sampling, 3 complete), sample count, four CPU level counts, minimum buffer percent (101 if unavailable during a capture), underrun delta and count of boosted samples. A boosted count of UINT32_MAX means CPU sampling was off. An underrun delta of UINT32_MAX means audio sampling was off. Reads leave the recording intact.
* 0xEA RECORDING with value 1 and up reads consecutive pages of the completed JSON recording when INFO bit 4 is set. Request 4096 bytes each time. The reply starts with three u32 fields for the recording start tick, JSON byte count and last-page flag (0 or 1). Append only the indicated bytes following this header. Discard the transfer if the start tick changes. The concatenated UTF-8 bytes match the disk file.

## Host sequencing

TIME_SITE has one pending request slot. After requesting a site, poll TIMINGS until it appears before the next request; after a stop, wait for an empty result. An unsupported or exclusively bound site may never appear, so use a bounded wait and report it as not timed. Stop timing after any collection or registration error. Report an unacknowledged stop as a failure, since timing may still be active.

INPUT wheel motion goes through Apple's accumulator, so a step is not exactly one list row. The host waits for motion to be consumed before lifting. Wheel motion on Now Playing changes volume, and a SCREEN capture does not stop a later screen change.

EVENT_LOG's underrun count covers only whole output buffers filled with silence because the queue was empty. Disk-power events follow the ATA controller clock gate, not the drive's spin state.

FAULT enters a panic handler with interrupts off, so a later RESET is never received. Recover with a fresh Center press on the panic screen. Menu + Center resets by another path and may discard the pending crash record.

## Emulator mailbox

The emulator has no USB controller. `make SDK=… MAILBOX=1` builds a variant that also polls a mailbox in its own memory every 100 ms and passes it to the same request handler. Turn on Debugging in Settings > Developer > USB Debug first. The mailbox exists from then until the next restart. The core's `rvx_last_log` then holds the address of the last line logged, which is the mailbox. Check for the tag before writing. After Debugging is turned off again, every request reports status 4.

| Field | |
|---|---|
| tag | "USBDBG" |
| setup | the 8-byte setup packet |
| status | 1 request, 2 done, 3 stall, 4 not this extension's |
| reply | address and length |

Never install that build on a device.
