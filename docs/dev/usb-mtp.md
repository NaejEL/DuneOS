# USB MTP: the PC and the board share the SD card

Design: [ADR 052](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/052-usb-file-transfer-is-mtp-not-msc.md). The board stays the only
owner of the FAT filesystem; the PC lists, reads, writes and deletes files through it, by
object. This page records how it is built, what it costs and what is not yet verified.

## Layout

| File | Role |
|---|---|
| `kernel/duneos_kernel/include/duneos/mtp.h` | The responder's interface: operations, response codes, the `mtp_fs_ops_t` filesystem table, the phases a transport follows. |
| `kernel/duneos_kernel/src/drivers/usb/mtp.c` | Pure (no ESP-IDF, FreeRTOS or TinyUSB): the datasets, the operations, the write coalescing, the UTF-8 / UTF-16 strings. Host-tested by `tests/host/test_mtp.c` against an in-memory filesystem. |
| `kernel/duneos_kernel/include/duneos/mtp_index.h`, `src/drivers/usb/mtp_index.c` | Pure and allocation-free: the object index (handle to parent and name) over caller-supplied record storage. |
| `kernel/duneos_kernel/include/duneos/mtp_identity.h` | The manufacturer, product and serial strings, shared by the USB string descriptors and the DeviceInfo dataset. |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c` | The TinyUSB side: the bulk container framing in a class driver, the POSIX-backed `mtp_fs_ops_t` over `/sd`, and the index storage (a file under `/data`, a RAM fallback). |
| `kernel/duneos_kernel/src/drivers/usb/usb_desc.c` | The descriptors: CDC + MTP, the latter as Still Image class 6/1/1 with bulk OUT, bulk IN and interrupt IN. |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb.c` | Starts the device; the restarts, the crash guard and the two USB modes. |

`board.yaml` `usb.mtp: { backend: sd }` makes bspgen emit `CONFIG_DUNEOS_DRV_USB_MTP=y`
and `DUNEOS_USB_MTP_BACKEND`. It is the default on the T-Embed and the CardPuter.

### `usb.msc` is the exclusive opt-in

`usb.msc` replaces `usb.mtp`; bspgen refuses both. It hands the PC the raw sectors, and
**the board cannot use its SD meanwhile**: see [USB MSC on a shared SPI
bus](usb-msc-shared-spi.md) for that mode (device-side `/sd` access fails from the host's
first sector transfer until the cable is unplugged). With MTP none of it is active: no
host-ownership probe is registered, device-side `/sd` access is never refused because of
USB, and no sdmmc error appears in the console when a PC is plugged in.

## How a transaction runs

The transport follows `mtp.h`: `mtp_command()` returns the phase.

- No data: send the response container (`mtp_resp_code`, `mtp_resp_params`).
- Device to host (GetDeviceInfo, GetObjectHandles, GetObject, ...): a data container whose
  length is `12 + mtp_out_length()`, filled from `mtp_out_read()`. Every chunk but the last is
  a whole number of 64-byte packets (a short packet ends a USB transfer), and a container
  whose length is a multiple of 64 gets a zero-length packet. Then `mtp_out_end()` and the
  response.
- Host to device (SendObjectInfo, SendObject): `mtp_in_write()` per received chunk, then
  `mtp_in_end()` and the response.

Everything runs in the TinyUSB task, like the MSC callbacks did. The filesystem ops are
plain POSIX calls on `/sd`, so each SD command takes the SD command-stream lock and runs
inside an `sd/xfer` liveness section; nothing here holds a lock across commands. The shell's
CDC port waits meanwhile: an operation that takes more than half a second, the free space of a
large card for one, is named in the kernel log.

### The handle table

An MTP handle must name the same object for the whole session, so the table is not a
RAM cache: it is an index over record storage (`mtp_index.c`).

- **Where.** `/data/.mtp/index`, a file on the LittleFS `userdata` partition, outside the
  exported `/sd` and costing no RAM. `drv_usb_mtp.c` creates it empty at OpenSession and
  deletes it at CloseSession and on bus reset or `DEVICE_RESET`. Its capacity is
  `CONFIG_DUNEOS_MTP_IDX_OBJECTS` (default 4096, at most 4096), further limited by the free
  space on `/data` (less a 16 KB slack).
- **Record.** 84 bytes per handle: handle, parent handle, two chain links, a directory flag,
  the name (63 UTF-8 bytes and a NUL). The record for handle `h` sits at slot `h - base`, so
  handle to record is one read. About 344 KB at 4096 objects.
- **Written once.** A record is written when its handle is issued and never rewritten, so the
  file only grows at its end (LittleFS rewrites everything after a write in the middle of a
  file). What changes later is two bitmaps in RAM (512 B each): *retired*, and *seen by the
  listing under way*.
- **Lookup.** Two chains of record links, with their heads in RAM (128 `uint16_t` each, 256 B
  each): one by `(parent, name)`, to find the handle of a listed name, and one by parent, to
  walk the children of a directory. A path is built by walking the parent links: at most
  `MTP_MAX_DEPTH + 1` record reads for GetObjectInfo and GetObject.
- **Lifetime.** The handle counter only grows within one boot: a handle is never given to a
  second object, and one from an earlier session is below the base of the current one, so it
  answers InvalidObjectHandle after CloseSession, after a bus reset, and after OpenSession
  again. OpenSession only opens the storage; GetObjectHandles fills the index directory by
  directory.
- **Identity** is `(parent handle, name)`. GetObjectHandles lists the directory, gives a handle
  to every name it has none for, and *retires* the handle of every child the listing did not
  see. `stat` answering `ENOENT` (or the type having changed) retires it too. A retired handle
  answers InvalidObjectHandle for good, and so does everything under a retired directory (the
  path walk meets it). A name that reappears after the responder has seen it absent is a new
  object with a new handle; if the delete and the recreate both fall between two refreshes, the
  object keeps its handle.
- **Past the capacity** objects are not listed (one `klog_w` per session) and SendObjectInfo
  answers Store_Full. Nothing is evicted and no handle is reused: a handle the host holds keeps
  answering.
- **Fallback.** When the file cannot be opened (`/data` absent in an older partition table, or
  nearly full) the index uses a RAM store of 64 records, taken from the heap for the length of
  the session (5376 bytes, only in that case), with the same rules and one `klog_w`.
- **A damaged index fails closed.** The file is open for the whole session, so an app unlinking
  it changes nothing; one overwriting a record makes the record's handle field disagree with
  its slot and the handle answers InvalidObjectHandle.
- **Limits kept.** A GetObjectHandles dataset is one 1 KB buffer: a directory with more than 255
  children is refused (General_Error), and a parent of 0 means the root, as before.

GetObjectInfo, GetObject and GetPartialObject `stat` the file first, so a size the board
changed is read right. A board-side change reaches the PC at its next refresh (no
ObjectAdded / ObjectRemoved event is sent).

### The write path

SendObject payload is gathered in one buffer and written in whole buffers: every write but
the last is `CONFIG_DUNEOS_MTP_WRITE_BUF` bytes (default 8192, a multiple of 512, at most
8192) at an offset that is a multiple of it. Writing each 512-byte bulk transfer with its
own `write()` is slow: the first carries the 12-byte container header, so every later write
starts 500 bytes past a sector and FatFS reads, modifies and rewrites two sectors each time
(61 KB/s measured), which is why the writes are gathered. The buffer is internal, DMA-capable RAM and exists only while
a SendObject is in progress: `mtp.c` takes it through the allocator it receives at `mtp_init`
(in the TinyUSB task, when SendObject starts, after the early checks) and gives it back when
the transfer ends, by success, error, cancel, device reset or bus reset. The datasets (at most
`MTP_DATASET_MAX`, 1024 B) have their own buffer, allocated when the interface is configured
and freed on bus reset. If the payload allocation fails, SendObject answers General_Error
before the file is opened (an existing file is not truncated), the object is retired, one
`klog_w` line (`alloc: no memory for the 8192 B SendObject buffer`) is written, and the session
stays usable; nothing waits. A host that retries after a refusal gets the same answer until
memory is back.

Liveness: no section is added. `sd_transaction_guarded()` in `vfs.c` already wraps
every `sdspi_host_do_transaction`, one SD command, in `sd/xfer` with a 5 s budget. An 8 KiB
write is 16 sectors in one CMD25 multi-block write; the SD spec allows 250 ms per block, so
the worst case is 16 x 250 ms = 4 s, under the 5 s budget. A larger buffer would risk a
liveness reboot on a slow card, which is why the Kconfig range stops at 8192. A write error
is sticky: the rest of the transfer is drained, the half-written file is removed and the
response is not OK.

### DeviceInfo

VendorExtensionID 6 with the description `microsoft.com: 1.0;` and version 100: without it
libmtp treats the device as plain PTP. The operations advertised are unchanged, so the
MTP-only ones libmtp may then try are answered as unsupported. Manufacturer, model and
serial are the USB string descriptors (`mtp_identity.h`): "DuneOS", "DuneOS Storage",
the chip MAC as 12 hex digits (`mtp_usb_serial_from_mac`; `000001` only if the efuse MAC cannot be read, and on boards flashed with an older build). The model and the USB product string are both "DuneOS Storage".

### What the host cannot do

Rename, move and object properties are not offered: a file manager that renames through
SetObjectPropValue will say so. Names over 63 UTF-8 bytes are not listed, names with `/`,
`\`, control characters, `.` or `..` are refused at SendObjectInfo (the PC cannot escape
`/sd`). Objects are limited to 4 GiB - 1.

### `dbt` as a libmtp client

`dbt deploy`, `flash sd`, `buildall` and `system deploy` take `--mtp` and push the
SD tree with libmtp through ctypes (`tools/dbt/mtp_libmtp.py`, the policy in
`tools/dbt/sdtarget.py`). It uses only operations listed above: folders are created with
SendObjectInfo, a file is replaced by DeleteObject then SendObject (there is no rename and no
SetObjectPropValue), and the skip manifest `/.dbt-deploy.json` is an ordinary file on the card.
The responder's limits show up there: a name over 63 bytes fails that file, a folder of more
than 255 children is refused, and a board flashed with an older build reports the serial `000001`, so two such boards are
told apart by `bus:devnum` only. A first push ran at about 7 files per second (674 files in
94 s). The user page is [Putting apps on the SD card from your PC](../user/deploying.md).

## Why not TinyUSB's own MTP class

TinyUSB has a device MTP class (`src/class/mtp/mtp_device.[ch]`, `CFG_TUD_MTP`). Its DeviceInfo is
static and its datasets come from six callbacks. DuneOS registers a class driver of its own through
`usbd_app_driver_get_cb` instead: it frames the bulk containers and leaves the datasets to `mtp.c`,
which the host tests run without USB.

`drv_usb_mtp.c` cannot include `duneos/osal.h`, because TinyUSB's `osal_mutex_t` and `osal_queue_t`
clash with the names of the DuneOS OSAL: its memory comes through `tusb/tusb_osal.h`.

## TinyUSB in the kernel

The device stack is the submodule `third_party/tinyusb`, unpatched, compiled into the kernel by
`kernel/duneos_kernel/CMakeLists.txt`. What DuneOS adds:

| File | Role |
|---|---|
| `src/drivers/usb/tusb/tusb_config.h` | The configuration: a full-speed device, buffer DMA, one CDC port. |
| `src/drivers/usb/tusb/tusb_os_custom.h`, `tusb_osal.[ch]` | TinyUSB's OS layer on `duneos/osal.h`: the event queue, the mutexes, the lock against the interrupt, and the device task (priority 5, core 1). |
| `src/drivers/usb/usb_desc.c` | The descriptors, as bytes. `tests/host/test_usb_desc.c` holds them. |
| `arch/xtensa_esp32s3/hal/hal_usb_otg.c` | The controller of the ESP32-S3 and the ESP32-P4: clock, reset, PHY, interrupt. |
| `arch/xtensa_esp32s3/hal/hal_usb_dwc2.c` | TinyUSB's controller driver, compiled with DuneOS's port layer in place of the one it ships for these chips. |
| `arch/*/hal/hal_usb.c` | The connector shared with USB-Serial/JTAG, per chip. |

Every wait ends. The task has 5 s to bring the controller up. One of TinyUSB's own locks held for
more than 5 s reboots the board and names `usb/lock` at the next boot. An event that finds the queue
full is dropped after 1 s, at once from the interrupt.

The CDC driver sends nothing before a host has configured the device: TinyUSB would put those bytes
on the control endpoint in the middle of the enumeration. `tests/host/test_usb_device.c` runs the
driver over the real stack against a simulated host and checks it.

A new version of the submodule: read `dwc2_esp32.h` again against `hal_usb_dwc2.c`, build the RP2350
boards too (they use the same submodule), and run the USB checks on one board of each chip.

## The RAM it costs

Measured from the T-Embed build (`xtensa-esp32s3-elf-size` on the objects; the CardPuter
links the same files).

- BSS: 2786 bytes in `drv_usb_mtp.o` (the index state with its two 512-byte bitmaps and two
  256-byte chain-head tables, the two 512-byte bulk buffers, the transport state); `mtp.o`
  and `mtp_index.o` have none. Flash: about 14.2 KB of code (`mtp.o` 8441 + `mtp_index.o`
  1591 + `drv_usb_mtp.o` 4165).
- Heap: one 1024-byte dataset buffer, allocated when the host configures the interface and
  freed on bus reset, plus the 8192-byte write buffer for the length of each SendObject only
  (not held until bus reset). In the fallback case (no `/data`) a
  5376-byte RAM index is added for the length of a session.
- The TinyUSB task has a stack of `DRV_USB_MTP_TASK_STACK` (8192) bytes, 4096 without MTP.
- Descriptor: 4 IN endpoints with CDC + MTP (CDC notification, CDC data, MTP data, MTP
  event); the ESP32-S3 has 5 IN endpoints including EP0.

BSS + heap is 10978 bytes (about 8.7 KB more in the fallback case, which only an older
partition table reaches). With the task
stack, about 15 KB of internal RAM on either board. The CardPuter has no PSRAM and its
internal RAM is the scarce resource ([ADR 008](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/008-memory-fragmentation.md), ADR 012 budget): that is the figure to weigh
there. `CONFIG_DUNEOS_MTP_WRITE_BUF` is the lever (down to 1024 bytes, at the price of
write speed). Free heap at runtime on the CardPuter has not been measured.

### The task stack budget

All MTP work (VFS, FatFS, sdspi) runs on the TinyUSB task. Its depth is bounded by
construction: `del_tree` is iterative (one path buffer edited in place, one `first_t`
listing frame of about 270 bytes, whatever the tree depth, `MTP_MAX_DEPTH` 8), the
longest frames are `vfs_list` (a 451-byte path buffer plus `struct stat`) under the
`del_tree` frame, and the `MTP_PATH_MAX` (192) buffers of the operations. That is about
1.3 KB of DuneOS frames before FatFS, which with its long-file-name buffers and the VFS
layers takes the rest: 4096 was too little, 8192 keeps the margin. The index adds I/O on
this task: LittleFS frames, including the deep `lfs_bd_crc` to `esp_partition_read` chain that
once overflowed `main_task`, plus a record or two on the stack of the operation
(`mtp_rec_t` 84 bytes, `MTP_PATH_MAX` 192). The high-water mark of the `usbd` task
(`uxTaskGetStackHighWaterMark`) is the figure to read on a board; the end-of-stack watchpoint
(`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`) is armed.

## The SD card administration gate

Design: [ADR 055](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/055-sd-card-administration.md), [sd-card-admin.md](sd-card-admin.md).
`mtp_session_open()` says whether a session is open and `mtp_set_admin_busy()` installs a probe.
OpenSession marks the session, asks the probe and, when an eject, remount or format is running,
rolls the session back and answers `Device_Busy` (0x2019); no filesystem operation can then reach
FatFS under the unmount. `drv_usb_mtp.c` registers `sd_admin_busy()` as the probe and the session
as the administrator's `-EBUSY` source. An open MTP session makes those three actions fail with
`EBUSY`, and the PC keeps browsing. Covered by `tests/host/test_mtp.c`.

## The ESP32-P4: one connector, two owners

The Guition's flashing connector is on the chip's PHY 0. By default USB-Serial/JTAG owns PHY 0
and the full-speed OTG controller owns PHY 1; `LP_SYS.usb_ctrl` swaps them. `board.yaml`
`usb.otg_port` (`speed: full`, `phy: 0`) says so, and bspgen emits `DUNEOS_USB_OTG_PHY`; the
same MTP and CDC code then runs on the full-speed controller, and only the register access and
the PHY switching differ (`arch/riscv32/hal/hal_usb.c`, behind `duneos/hal_usb.h`).

- **Taking PHY 0.** `duneos_hal_usb_phy_take()` selects PHY 0 for the OTG
  controller, raises the drive strength of GPIO24/25, and disables the USB-Serial/JTAG pad, which
  is now mapped to GPIO26/27: the pins of `/dev/uart1` and the RS-485 driver.
  `duneos_hal_usb_otg_start()` then sets the controller up, as on the S3.
- **Giving it back.** The selector is in the low-power domain: neither `esp_restart()` (CPUs
  only) nor a core reset clears it. Every restart the driver asks for (`reboot`, `reboot
  download`, `usbmode`, the 1200 and 2400 baud touches, both guards) goes through
  `drv_usb_restart()`, which clears the crash guard, detaches from the bus (`tud_disconnect()`,
  then 150 ms so the PC sees it leave), gives PHY 0 back and only then resets the whole digital
  system. The driver also registers that function as an `esp_register_shutdown_handler()` handler,
  so a caller of `esp_restart()` (the `reboot` command, the companion update) is routed to it
  after the handlers registered later have run, and ESP-IDF's own CPU-only reset is never
  reached. It does not return, so the handlers registered before it (the timer service's
  timekeeping sync) are skipped. The one exception is a liveness reboot (a stuck kernel path, or a
  stop that waits on a kernel section with no progress for 15 s,
  `duneos_liveness_guard_rebooting()`): it keeps the crash guard armed, so a reboot loop inside
  the window still reaches mode B. A restart nothing asked for (panic, watchdog) is repaired at
  the next boot, which gives PHY 0 back before any other USB action.
- **Mode B.** `usbmode jtag`, `reboot download` and the guards restart without TinyUSB: the
  connector is USB-Serial/JTAG again and the kernel installs its driver. `jtag_shell` opens the
  secondary console (`/dev/secondary`, already registered by ESP-IDF, so no `esp_vfs` slot is
  taken) while `usb_shell` finds `/dev/ttyGS0` with nothing behind it (`ENODEV`) and idles. In
  the normal mode `jtag_shell` finds the CDC port and exits. The mode is one-shot: it lives in
  `LP_STORE11` (`usb_boot_mode.h`), which reads zero after a power-on reset. Its upper byte
  holds why (requested, crash guard, no host), and `dmesg` prints it.
- **Download.** `reboot download` restarts into mode B, where esptool resets the chip into the
  ROM itself, as at every flash of this board; the forced-download bit of the ROM is not used,
  so nothing persistent can trap the board in the ROM. `dbt` accepts a 303a:1001 device on the
  board's own USB port as the board in download mode.
- **Crash guard (shipped).** `LP_STORE12` holds a count armed when the driver takes the PHY and
  cleared after 10 s or by any deliberate restart. After two boots in a row that ended inside
  the window, the next boot is mode B. An app that crashes at every boot reaches it too.
  The ESP32-S3 boards have the same guard, with one difference: the chip's reset reason is known,
  so only a panic, a watchdog or a liveness reboot counts. The reset button is a power-on reset and
  never does, and neither does a brownout or a deep sleep.
- **Commissioning build (`kconfig/sdkconfig.usb-fallback`, opt-in, never shipped).** A host that has not
  configured the bus within 30 s, whatever the reason, sends the board to mode B; the
  low-power watchdog, set to reset the RTC domain, backs it up at 60 s. A watchdog reset reads as
  the fallback at the next boot only when a word kept across the reset says the build armed it
  and no host ever configured the bus: esptool's own `--after watchdog-reset`, which `dbt` uses
  after every flash, gives the same reset reason and must not send the board to mode B. `CONFIG_DUNEOS_USB_COMMISSION_DETACHED` keeps
  the device detached on purpose and `..._NO_TIMER` (only with the detached option) leaves the
  watchdog alone to prove it. Each build is one command, in its own build directory:
  `python3 tools/dbt.py flash kernel --build-only --net-tune usb-fallback` (or
  `usb-fallback-detached`, `usb-fallback-watchdog`). On the ESP32-S3 the build has the two time
  limits, 30 s and 90 s, and neither the watchdog nor the register log.
  A host-less start (battery, charger) is not a failure of the shipped build, which has no time
  limit.
  The commissioning build never stays on a host's word: it gives the connector back after 90 s
  whatever the host did (the watchdog is fed while the timer lives, so a stopped CPU is still
  reset within 60 s), and once a second it records the OTG controller's and the PHY selector's
  registers, when they changed, in memory a reset keeps. The next boot, in mode B, prints them
  in `dmesg` (lines `diag`), so a run that ends in silence still leaves a readable log.
- **Pins 24 to 27 and the pad bits.** ESP-IDF's pin functions for the ESP32-P4 write the USB pad
  and pull-up bits of the controller their pin number belongs to by default: a call on GPIO24/25
  writes USB-Serial/JTAG's, a call on GPIO26/27 writes the OTG controller's. With the PHYs
  swapped, a pin call on GPIO26/27 (the UART1 and RS-485 pair of the Guition, a `/dev/gpiochip0`
  request) switches off the pad of the OTG controller sitting on PHY 0. That is not made safe by
  switching it back on: a pad off for a few microseconds is already read by the receiver as a bus
  reset, the controller drops its address and the host, which saw nothing, talks to a device that
  no longer answers. So while the PHYs are swapped **the pad is never off, not for a microsecond**:
  no ESP-IDF pin function is called on GPIO 24 to 27. The kernel asks `duneos_hal_usb_pin_shared()`
  (`duneos/hal_usb.h`) and, when it is true, the pad calls of the HAL write the IO MUX field and,
  for the matrix and the output enable, the controller's own registers, and no USB bit. They
  live in one header, `ll_pad.h`, the only place that may call the ESP-IDF pad functions. GPIO24/25 are the live D- and D+: a pin request on them is refused with `EBUSY`. Mode
  B and every board without `usb.otg_port` are untouched. `UART1` on these pads is released by the
  same routines when it is closed.
- **Figures of the fix on the Guition** (shipped kernel, mode A): 31 shell commands answered out of
  31 over two runs of 90 s; `usbmode jtag` and back; download mode by the shell and by the 1200 baud
  touch; `flash` and `system flash` from the running board; ten reboots (6 to 15 s each); a 20 MiB file
  copied both ways with equal contents at 392 to 397 KB/s; three uploads cut in three different
  ways; 508 files deployed with 0 failed and no alarm.
- **Which controller.** The full-speed one (`0x50040000`), port 0 of TinyUSB; the high-speed one
  is not used. The driver runs in buffer DMA mode.
- **Buffers and cache.** TinyUSB's DWC2 driver runs in DMA mode on the P4, whose L1 cache line is
  64 B. The two 512-byte bulk buffers of `drv_usb_mtp.c` are `aligned(64)` and a whole number of
  lines, so they share a line with nothing, and sit in internal RAM (`nm -S` shows both on a
  64-byte boundary in the HP L2 memory). The SendObject buffer is taken 64-byte aligned from the
  DMA-capable heap. The cache clean and invalidate around each transfer are TinyUSB's DWC2
  driver's; DuneOS adds none.
- **Speed.** A full-speed port caps bulk transfers near 1.2 MB/s; the S3 boards read at 201 to
  270 KB/s. The Guition's own throughput and its RAM cost with a session open have not been
  measured yet.
- **Image size.** The Guition kernel image is 1004096 B without USB and 1062048 B with TinyUSB, CDC
  and MTP (57952 B more), in the 1572864 B application partition. The CardPuter and T-Embed
  kernels have the same SHA-256 as the ones built before this support on every loadable section
  except the application descriptor. So do all the `.dap` files `dbt buildall` makes for them
  (140 on the CardPuter, 147 on the T-Embed) except `usb_shell.dap`, 68 B larger on both: it now
  idles when `/dev/ttyGS0` answers `ENODEV`.

## Limits and untested areas

Verified on hardware: enumeration of CDC + MTP, a file round trip, and no task watchdog
during a transfer. Not yet verified, or only partly:

1. **Throughput and the liveness budget.** An 8 KiB write is one CMD25 of 16 blocks, 4 s at the
   SD-spec worst case against the 5 s `sd/xfer` section; a slow card is the risk. A directory
   listing `stat`s every entry, so a very large directory is slow. The first enumeration writes
   one record per object to LittleFS, with the flash cache disabled during erases: it may
   stall USB servicing.
2. **Events.** The PC sees board-side changes on its next refresh; no ObjectAdded /
   ObjectRemoved is sent.
3. **RAM** on the CardPuter (see above) and the `usbd` task's stack high-water mark with the
   index I/O.
4. **Unknown-length uploads.** A SendObject whose container length is 0xFFFFFFFF ends on the
   first bulk OUT transfer shorter than the 512 bytes asked for (`mtp_rx_done`, host-tested);
   a host stream whose last transfer is exactly 512 bytes ends on the zero-length packet.
5. **Hosts.** Only Linux (gvfs and `mtp-tools`) has run; the descriptor on Windows (native)
   and the macOS client is untested.
6. **The commissioning marker across the low-power watchdog reset.** The word that tells the
   fallback reset from esptool's `--after watchdog-reset` lives in `RTC_NOINIT` memory; that it
   survives the P4's low-power watchdog reset (which resets the RTC domain) is not proven, and
   rests on a test of the watchdog-only variant (`usb-fallback-watchdog`, timer off) on the
   Guition. If
   it does not survive, the fallback no longer reads as one and the board boots normally.
