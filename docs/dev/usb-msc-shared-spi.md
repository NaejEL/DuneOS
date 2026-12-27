# USB MSC on a shared SPI bus

> **MSC is not the default.** The boards declare `usb.mtp`
> ([USB MTP file transfer](usb-mtp.md), [ADR 052](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)):
> the board keeps using `/sd` while a PC is plugged in. This page describes the explicit,
> exclusive `usb.msc` option, which hands the PC the raw sectors, and what holds for every
> user of the SD card's bus. bspgen refuses both options together.

The T-Embed carries the SD card (CS 13), the ST7789 (CS 41) and the CC1101 (CS 12) on one
bus, SPI2 (`DUNEOS_SD_BUS_SHARED`). It once froze in a bulk MSC write, on a battery with its
reset button under the battery. So on this path every failure ends in an error or in a
reboot, never in a wait without a bound.

## (a) Who runs the MSC callbacks

TinyUSB's task, at priority 5, on core 1 of a dual-core chip. Every callback TinyUSB asks
for is in `drivers/usb/drv_usb_msc_io.c`, so esp_tinyusb's own storage layer is not linked:
it waits on its mutex without a limit, and it tells the host a write succeeded before it
writes. Here `tud_msc_write10_cb` returns once the sectors are on the card, and a failure
is a CHECK CONDITION on that very command (MEDIUM ERROR), not a silent loss.

## (b) Every wait on the sector path

| Wait | Where | Bound |
|---|---|---|
| the card's command stream | `duneos_vfs_sd_bus_lock`, called by `msc_guard.c` | 1 s (`DUNEOS_MSC_BUS_WAIT_MS`), then NOT READY to the host |
| the SPI bus | `duneos_hal_spi_acquire` in `sd_slot_spi.c` | 1 s, then `-ETIMEDOUT` |
| one SPI transfer | `ll_spi_xfer.h` | twice the wire time and 200 ms, then the controller is reset |
| the card, storing a block | `sd_spi.c` | 2 s (`DUNEOS_SD_SPI_WAIT_MS`) |
| the first byte of a block read | `sd_spi.c` | 500 ms |
| one whole command, the recovery of the one before included | `sd_spi.c` | 4 s (`DUNEOS_SD_SPI_TOTAL_MS`) |
| the same command, last resort | the liveness section `sd/xfer` | 5 s, then the board reboots |

A wait for the card looks at the line for up to a millisecond, then once a millisecond: a
card may be busy for 250 ms, and the core is free meanwhile. A transfer longer than 60 µs on the wire
sleeps until its interrupt.

### A write that is cut

A transfer may fail in the middle of a block, and a card may still be storing one. The next
command then starts by bringing the card back, inside its own bound: it clocks out the rest
of the block as 0xFF, which the card rejects by its CRC16, so the sector keeps its old
content; it stops a multi-block write; it waits until the card is ready. The write is then
sent again, up to three times in all while less than a second has gone. Each sector of a
write that still failed holds its old or its new content, never a mix, and the file system
is as after a power cut between two sectors. `tests/host/test_sd_card.c` cuts a write at
every byte, with a card that stores in 30 µs, 3 ms and 400 ms, and pulls it out at every
byte.

## (c) How each user of the bus is serialised

One lock per bus, in `hal_spi.c`, held by one owner at a time and waited for with a bound.

- **The SD card** holds it for one operation: 64 sectors at most, their status and, after a
  failure, the retry. Above it, the card's command stream has a lock of its own, which the
  MSC task holds for a whole sector transfer, so a device-side command never falls in the
  middle of a host's.
- **The display** and **the CC1101** (`/dev/spidev1.0`) hold it for one transfer: 4 KiB of
  pixels, or one transfer of a message. A chip select is a GPIO the kernel drives; it is
  high before it becomes an output and stays high after its device is closed.

A tenant that cannot have the bus within 5 s gets an error.

## (d) Device-side `/sd` while the host has the medium

`/sd` stays mounted. From the host's first sector transfer until the bus is unconfigured
(`TINYUSB_EVENT_DETACHED`, or `tud_mounted()` false), `duneos_vfs_sd_enter` refuses every
device-side SD command: two FAT caches over the same sectors would undo each other. The
state is the pure `duneos_msc_host_t` machine in `msc_guard.c` (`tests/host/test_msc_guard.c`).
A cable into a PC that has not read the card yet does not take the medium, so
`/sd/init.yaml` and the SD apps load.

An **eject is not seen**: the medium stays the host's until the cable is unplugged.

The refusal reaches an app as `EIO`: FatFS maps a disk failure to `FR_DISK_ERR`. One
`klog_w` ("SD busy: the USB host owns the medium") is logged per busy window.

`/dev/sdctl` refuses eject, remount and format with `EBUSY` while MSC is built in
([sd-card-admin.md](sd-card-admin.md)).

## (e) Untested behaviours

- That an SD transfer against the display or the CC1101 is what froze the T-Embed.
- Whether Windows, macOS and Linux retry a NOT READY quietly.
- Whether tinyusb keeps the sense set through `tud_msc_set_sense` when the callback
  returns `-1`, or overwrites it with its own.
- A stale device FatFS cache: after the host wrote the card and the bus went away, `/sd` is
  read again with no remount.
