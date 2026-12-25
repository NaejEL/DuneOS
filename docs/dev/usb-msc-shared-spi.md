# USB MSC on a shared SPI bus

> **MSC is no longer the default.** Both boards now declare `usb.mtp`
> ([USB MTP file transfer](usb-mtp.md), [ADR 052](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)):
> the board keeps using `/sd` while a PC is plugged in. Everything below describes the
> explicit, exclusive `usb.msc` option, which hands the PC the raw sectors: the board cannot
> use its SD meanwhile (section (d)). The two options are exclusive and bspgen refuses both.

The T-Embed once froze in a bulk MSC write. This
page records what was read in the sources the build pins (`esp_tinyusb` 2.2.0 from
`dependencies.lock`, and ESP-IDF v6.0.1, the version of that time) and what the kernel now does about it. The
root cause is **not** proven; only a run on the board can prove the fix.

The T-Embed carries the SD card (CS 13), the ST7789 (CS 41) and the CC1101
(CS 12) on one bus, SPI2 (`DUNEOS_SD_BUS_SHARED`). The CardPuter's SD is alone on
its bus and runs the same MSC code.

## (a) Who runs the MSC callbacks

- `tud_msc_read10_cb` (`esp_tinyusb/tinyusb_msc.c:1253`) runs in the TinyUSB task.
  That task is created by `tinyusb_task.c:145` (`xTaskCreatePinnedToCore`, name
  `TinyUSB`) at priority 5 (`TINYUSB_DEFAULT_TASK_PRIO`,
  `tinyusb_default_config.h:85`), pinned to core 1 on a dual-core build
  (`tinyusb_default_config.h:74`).
- `tud_msc_write10_cb` (`tinyusb_msc.c:1267`) copies the data into one buffer and
  returns success at once; the SD write runs later as `tusb_write_func`
  (`tinyusb_msc.c:305`), deferred with `usbd_defer_func` (`:382`) to the **same**
  TinyUSB task. Its error is only logged (`:324`): the host was already told the
  write succeeded.

DuneOS now replaces both callbacks. `kernel/duneos_kernel/CMakeLists.txt` links with
`--wrap=tud_msc_read10_cb --wrap=tud_msc_write10_cb`, and
`drivers/usb/drv_usb_msc_io.c` (`__wrap_tud_msc_read10_cb` `:93`,
`__wrap_tud_msc_write10_cb` `:99`) does the transfer inline, in the same TinyUSB
task, with `sdmmc_read_sectors` / `sdmmc_write_sectors`. Both reach
`duneos_msc_guarded_io` at `drv_usb_msc_io.c:79`.

## (b) Every wait on the sector path

| Wait | Where | Bounded? |
|---|---|---|
| esp_tinyusb storage mutex | `tinyusb_msc.c:255` (read), `:290` (write) | **No**: `portMAX_DELAY`. No longer on the path: the wrapped callbacks never take it. |
| DuneOS SD command-stream lock | `vfs.c:256` `duneos_vfs_sd_bus_lock`, called by `msc_guard.c` with `DUNEOS_MSC_BUS_WAIT_MS` | Yes: 1 s, then NOT READY to the host. |
| sdspi bus acquire, per command | `esp_driver_sdspi/src/sdspi_host.c:500` `spi_device_acquire_bus(..., portMAX_DELAY)` | **No**, and it cannot be: `spi_master.c:1317` rejects any finite wait ("acquire finite time not supported now"). |
| sdspi busy poll after a write | `sdspi_host.c:611` `poll_busy`, timeout from the command | Yes: `host.command_timeout_ms` = `DUNEOS_SD_CMD_TIMEOUT_MS` 2000 ms (sdspi's defaults would be 5000 ms for a write, 1000 ms otherwise; see the watchdog note below). |
| sdspi data-token poll | `sdspi_host.c:652` `poll_data_token` | Yes: the command timeout. |
| the whole command | `vfs.c:306` `sd_transaction_guarded`, section `sd/xfer` | Yes: 5000 ms, then the board reboots. |

Every MSC sector command reaches `sd_transaction_guarded` because the card copies
`host.do_transaction` at mount (`vfs.c:323`), so the MSC sector path runs inside
liveness sections: one `sd/xfer` section per SD command, never one around a
whole transfer.

### The busy spin and the task watchdog

`poll_busy` spins on the CPU without yielding for as long as the command timeout
(5 s for a write by sdspi's default), at priority 5 on core 1, where IDLE1
lives. With the liveness sections the task watchdog (5 s, panic, IDLE1 watched) would then
reboot the board on a card that merely answers late, and the display and the CC1101
would be starved the whole time. The chosen fix is the bound, not a yield (sdspi's
spin is not ours to change): `vfs.c:324` sets `host.command_timeout_ms` to
`DUNEOS_SD_CMD_TIMEOUT_MS` (2000 ms, `liveness_guard.h`), strictly below
`CONFIG_ESP_TASK_WDT_TIMEOUT_S`. A card slower than that fails the transfer (a
MEDIUM ERROR to the host), it does not reboot the board, which is the "no
progress, not duration" rule applied to the CPU. A healthy card's worst block write is
250 ms (500 ms SDXC), so the margin is 4x. Two spins in one command (block, then
STOP_TRAN) are separated by transfers that block and let IDLE1 run.

### Write failures reach the host

esp_tinyusb acknowledges a write, then writes the sectors later from a deferred
function that only logs a failure (`tinyusb_msc.c:324`). That path is gone: the
wrapped `tud_msc_write10_cb` does the sector write before it returns, so a failure is
the callback's `-1` plus `tud_msc_set_sense`, and the host gets a CHECK CONDITION on
that very command (MEDIUM ERROR, ASC 0x0C), not a silent loss.

The unbounded wait that remains is sdspi's own bus acquire. It is held by
one other SPI2 transaction at a time (see (c)), so what bounds it in practice is
that transaction's own timeout. The MSC bound therefore lives one level up, on
a DuneOS lock, and the 5 s `sd/xfer` section is the backstop behind it.

## (c) How each SPI2 user is serialised against SD sector I/O

- **SD commands, all users.** `host.do_transaction` is `sd_transaction_guarded`
  (`vfs.c:289`), copied into the card at mount. FatFS, app `open`/`read`/`write`
  and MSC all arrive there. A device-side task takes the DuneOS SD lock for one
  command (5 s bound, then `ESP_ERR_TIMEOUT`). The MSC task takes it **once per
  sector transfer** (`duneos_vfs_sd_bus_lock`), so a host sector is never split by
  a device command, and its own commands inside the transfer see it as the owner
  and do not take it again.
- **Display (ST7789).** `spi_device_polling_transmit` (interrupt-driven
  `spi_device_transmit` only when the bus is not shared; see the note below) under the `drv_fb_st7789` mutex
  (`st7789_hw.c`, `drv_fb_st7789.c:144-185`). It does not take the DuneOS
  SD lock. ESP-IDF's per-bus lock orders it against `sdspi`: one SD command holds
  the bus (`spi_device_acquire_bus`), a display transaction queues until the
  command ends, and the reverse. Per-command, so no DuneOS driver holds the bus
  across transactions. The display does **not** yield SPI2 to MSC.
- **CC1101 apps (`/dev/spidev1.0`).** A per-node mutex with `portMAX_DELAY`
  (`drv_spi.c`) around one transfer, or around one `SPI_IOC_MESSAGE` (each of its
  transfers is its own chip-select cycle, so no message holds the bus across
  transfers); the bus itself is ESP-IDF's bus lock again. Its transfers are
  polling transactions (`hal_spi.c`), because the bus is shared.

**Every tenant of a shared bus polls.** `sdspi` sends its commands and
status bytes as polling transactions under `spi_device_acquire_bus()`; its
512-byte data blocks go out as interrupt-driven transactions (`sdspi_host.c`),
so the interrupt path is not unused on the SD side. Mixed with an interrupt-driven
tenant, ESP-IDF's bus lock lost a wake-up on the board: with `subghz`
sweeping the CC1101 and an SD read starting (an MTP transfer on the TinyUSB task),
the SPI2 interrupt was left disabled in the interrupt matrix with the CC1101's
transfer already finished (`trans_done` raised, `CMD.USR` clear). The SD read then
waited forever in `spi_device_acquire_bus` and `sd/xfer` rebooted the board after
5 s. Interrupt-driven SPI is therefore not used on a bus the SD card shares: the
display (`DUNEOS_DISPLAY_BUS_SHARED`) and spidev nodes on an attached bus poll.

## (d) Device-side `/sd` while the host has the medium

Both are live. `drv_usb_register()` (`drv_usb.c`) creates the storage with
`TINYUSB_MSC_STORAGE_MOUNT_USB` over the card `vfs.c` mounted, with
`auto_mount_off` (`drv_usb.c:217`). `tud_test_unit_ready` always reports ready, so
FatFS keeps `/sd` mounted with its own cache and the host mounts the same sectors:
a device write and a host write can each undo the other's FAT.

The rule: from the host's first sector transfer (`__wrap_tud_msc_read10_cb` /
`write10_cb` raise `DUNEOS_MSC_EV_SECTOR_IO`, `drv_usb_msc_io.c`) until the bus is
unconfigured (`TINYUSB_EVENT_DETACHED` in `usb_event_cb`, or `tud_mounted()` false
seen by the probe `host_has_the_medium`, both `drv_usb.c`), `sd_transaction_guarded` refuses every device-side SD command. The
state is the pure `duneos_msc_host_t` machine in `msc_guard.c`, covered by
`tests/host/test_msc_guard.c`. A cable into a PC that has not yet read the card
(every board, CardPuter included, while it boots) does not take the medium, so
`/sd/init.yaml` and the SD apps load; an unplugged or charger-only board keeps its
`/sd`. A host that probes the card at plug-in (Windows and most file managers do)
takes it from that moment.

An **eject is not seen**: `tud_msc_start_stop_cb` was tried with `--wrap`, and the
link map shows tinyusb's `msc_device.c` does not reference the wrapped symbol (it
holds its own weak definition), so the hook would never fire. The medium therefore
stays the host's until the cable is unplugged.

The refusal reaches an app as `EIO`, **not** `-EBUSY`: FatFS maps a
diskio failure to `FR_DISK_ERR`, and the only in-scope place that could change it,
`vfs.c`, does not own the FAT backend's calls (`src/vfs/vfs_fat.c` maps the `FRESULT`).
`duneos_vfs_path_busy()` is the `-EBUSY` answer for a path on `/sd`, but wiring
it into the app-facing wrappers (`api.c`, `symbols.c`) is not done yet. One `klog_w` ("SD busy: the USB
host owns the medium") is logged per busy window.

### No second FAT mount on `/sd`

esp_tinyusb would call `esp_vfs_fat_register("/sd")` (`tinyusb_msc.c:488-495`,
inferred, not tested) if the storage switched to `MOUNT_APP`, a second FAT mount on
`/sd` beside the native one (`vfs_fat.c`) over the same card. The storage therefore never leaves `MOUNT_USB`: the previous
`duneos_usb_msc_expose`/`duneos_usb_msc_reclaim` pair, which nothing called and which
would have made that switch, is removed.

## (f) Ejecting the card from Settings

`/dev/sdctl` refuses eject, remount and format with `EBUSY` whenever the MSC storage is
registered (`duneos_vfs_sd_msc_registered()`) or the host owns the medium, never only while the
host owns it: the storage holds the boot `sdmmc_card_t`, which an unmount frees, and runtime MSC
detach has never run on a board. None of the actions frees the SPI bus on any board, so what
this page says about `spi_bus_free` and the shared bus is unchanged
([ADR 055](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/055-sd-card-administration.md), [sd-card-admin.md](sd-card-admin.md)).

## (e) Untested behaviours

- That an MSC sector race with the display or the CC1101 is what froze the
  T-Embed. Nothing in the sources above proves it; only the board can answer it.
- That 1 s is long enough for a healthy but slow card: a device-side
  command takes the lock for the duration of one command (at most 2 s), so a
  host sector can time out with NOT READY. The host retries; whether
  Windows/macOS/Linux do so quietly is untested.
- That 2 s (`DUNEOS_SD_CMD_TIMEOUT_MS`) is long enough for every card the T-Embed
  will see: a card whose block write exceeds it now reports MEDIUM ERROR instead of
  completing late.
- That the 1 s lock wait is free of a priority inversion: the lock is a binary
  semaphore, not a mutex, and a lower-priority device task can hold it while the
  priority-5 TinyUSB task waits.
- That the CardPuter, which shares this code, still copies 20 MB and reads it
  back identically.
- Whether tinyusb 0.19 `msc_device.c` keeps the sense set by the callback through
  `tud_msc_set_sense` when the callback returns `-1`, or overwrites it with its own
  generic one. The tinyusb sources are not in the worktree, so this was not read.
- Whether `tinyusb_msc_get_storage_mount_point` takes esp_tinyusb's `portMAX_DELAY`
  mutex. It could not be read here; the sector path and the device-side SD commands
  no longer call it (the storage state is tracked in `drv_usb.c`), so the question no
  longer matters for the bound.
- A stale device FatFS cache: after the host wrote the card and the bus went away,
  `/sd` is read again with no remount, so FatFS may still hold FAT/directory
  sectors from before the host's writes.
- That the `--wrap` of the sector callbacks took effect: **checked on the T-Embed
  build.** `build/duneos.map` defines `__wrap_tud_msc_read10_cb` and
  `__wrap_tud_msc_write10_cb` in `drv_usb_msc_io.c.obj` and its cross-reference
  lists tinyusb's `msc_device.c.obj` as their referrer. The same check for the
  CardPuter could not be run (see the build note in the PR).
