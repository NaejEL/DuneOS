# USB MTP: the PC and the board share the SD card

SD-BUSY-01 ([spec](../../specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md),
[ADR 052](../adr/052-usb-file-transfer-is-mtp-not-msc.md)). The board stays the only
owner of the FAT filesystem; the PC lists, reads, writes and deletes files through it, by
object. This page records how it is built, what it costs, and, in "Not yet verified", what
the authoring run could not check.

## Layout

| File | Role |
|---|---|
| `kernel/duneos_kernel/include/duneos/mtp.h` | The responder's interface: operations, response codes, the `mtp_fs_ops_t` filesystem table, the phases a transport follows. |
| `kernel/duneos_kernel/src/drivers/usb/mtp.c` | Pure (no ESP-IDF, FreeRTOS or TinyUSB): the object-handle table, the datasets, the operations, the UTF-8 / UTF-16 strings. Host-tested by `tests/host/test_mtp.c` against an in-memory filesystem. |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c` | The TinyUSB side: the bulk container framing in a class driver, and the POSIX-backed `mtp_fs_ops_t` over `/sd`. |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp_priv.h` | The interface descriptor (Still Image class 6/1/1, bulk OUT, bulk IN, interrupt IN). |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb.c` | The configuration descriptor: CDC + MTP. |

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
inside a BRICK-01 `sd/xfer` liveness section; nothing here holds a lock across commands.

### The handle table

`mtp_obj_t` entries hold handle, parent, name, size, mtime. Handles are never reused within a
session. GetObjectHandles re-lists the directory: new entries get handles, entries that
vanished are dropped with their descendants, so a file the board created or deleted shows
up at the PC's next refresh (no ObjectAdded / ObjectRemoved event is sent). GetObjectInfo,
GetObject and GetPartialObject `stat` the file first, so a size the board changed is read
right and a deleted file answers InvalidObjectHandle. When the table is full the entries
outside the listed directory's chain are dropped (the PC re-lists); a directory with more
children than slots lists the first ones.

### What the host cannot do

Rename, move and object properties are not offered: a file manager that renames through
SetObjectPropValue will say so. Names over 63 UTF-8 bytes are not listed, names with `/`,
`\`, control characters, `.` or `..` are refused at SendObjectInfo (the PC cannot escape
`/sd`). Objects are limited to 4 GiB - 1.

## Why not TinyUSB's own MTP class

Checked against the pinned sources (`espressif__tinyusb` 0.19.0, `espressif__esp_tinyusb`
2.2.0, `managed_components/`). TinyUSB 0.19 does ship a device MTP class
(`src/class/mtp/mtp_device.[ch]`, driver table entry in `usbd.c` under `CFG_TUD_MTP`, default
`0`). It cannot be switched on through esp_tinyusb 2.2.0:

- esp_tinyusb's `tusb_config.h` has no `CFG_TUD_MTP` and its Kconfig has no MTP option (its
  class counts are `CONFIG_TINYUSB_CDC_COUNT`, `..._MSC_ENABLED`, `..._HID_COUNT`, ...).
- The `espressif__tinyusb` `CMakeLists.txt` lists the `*_device.c` of cdc, hid, midi, msc,
  vendor, audio, video, bth, usbtmc, net, dfu: not `mtp_device.c`, so the class is not even
  compiled.
- The class also needs `CFG_TUD_MTP_EP_BUFSIZE`, `CFG_TUD_MTP_EP_CONTROL_BUFSIZE` and the
  `CFG_TUD_MTP_DEVICEINFO_*` lists, and six callbacks (`tud_mtp_command_received_cb`,
  `tud_mtp_data_xfer_cb`, `tud_mtp_data_complete_cb`, `tud_mtp_response_complete_cb`,
  `tud_mtp_request_cancel_cb`, `tud_mtp_request_device_reset_cb`, plus the status requests).

Enabling it would mean patching or re-compiling a managed component from the kernel's build
(regenerated by the component manager), for a class whose DeviceInfo is static. DuneOS
instead registers an application class driver through `usbd_app_driver_get_cb`, a hook
esp_tinyusb does not define, which frames the bulk containers itself and leaves the datasets
to `mtp.c`. The kernel build links cleanly with it (no duplicate definition).

Two compile constraints met on the way: `usbd_edpt_xfer` has four arguments in this
TinyUSB (`usbd_pvt.h`), and `drv_usb_mtp.c` cannot include `duneos/osal.h` because TinyUSB's
`osal_mutex_t` / `osal_queue_t` clash with the DuneOS OSAL's, so the object table comes from
plain `calloc`.

## The RAM it costs

Measured from the T-Embed build (`xtensa-esp32s3-elf-size` on the objects; the CardPuter
links the same two files, see "Builds"):

- BSS: 2214 bytes in `drv_usb_mtp.o` (`mtp_t` with its 1 KB dataset buffer, the two 512-byte
  bulk buffers, the transport state); `mtp.o` has none. Flash: about 11.3 KB of code
  (`mtp.o` 8195 + `drv_usb_mtp.o` 3091).
- Heap: `MTP_TABLE_SLOTS` (64) handle entries of `sizeof(mtp_obj_t)` = 84 bytes = 5376
  bytes, allocated when the host configures the interface and freed on bus reset.
- The TinyUSB task stack goes from esp_tinyusb's 4096 to `DRV_USB_MTP_TASK_STACK` (8192):
  4 KB more, taken at `tinyusb_driver_install()`.
- Descriptor: 4 IN endpoints with CDC + MTP (CDC notification, CDC data, MTP data, MTP
  event); the ESP32-S3 has 5 IN endpoints including EP0.

Total on either board: about 11.7 KB of internal RAM (2.2 KB BSS + 5.4 KB heap + 4 KB
stack). The CardPuter has no PSRAM and its internal RAM is the scarce resource (ADR 008,
ADR 012 budget): that is the figure to weigh there. If it does not fit,
`MTP_TABLE_SLOTS` in `drv_usb_mtp.c` is the lever, and the spec's fallback applies: say so
here and keep the CardPuter on its previous USB mode. Free heap at runtime on the CardPuter
is a board run.

### The task stack budget

All MTP work (VFS, FatFS, sdspi) runs on the TinyUSB task. Its depth is bounded by
construction: `del_tree` is iterative (one path buffer edited in place, one `first_t`
listing frame of about 270 bytes, whatever the tree depth, `MTP_MAX_DEPTH` 8), the
longest frames are `vfs_list` (a 451-byte path buffer plus `struct stat`) under the
`del_tree` frame, and the `MTP_PATH_MAX` (192) buffers of the operations. That is about
1.3 KB of DuneOS frames before FatFS, which with its long-file-name buffers and the VFS
layers takes the rest: 4096 was too little, 8192 keeps the margin. A measured high-water
mark is a board run (`uxTaskGetStackHighWaterMark` of the `usbd` task).

## Builds

`dbt flash kernel --build-only` built clean for the T-Embed (`lilygo-t-embed-cc1101`, the
board `.duneos_board` names). The CardPuter could not be built in the same cycle: `dbt flash
kernel` has no `--board` option and switching boards means rewriting `.duneos_board`, which
the cycle may not do. Its `board.yaml` generates the same `CONFIG_DUNEOS_DRV_USB_MTP=y` +
`CONFIG_DUNEOS_DRV_USB_CDC=y` fragment and takes the same two source files; a build there
is the first thing to run after `echo m5stack-cardputer > .duneos_board`, bspgen and a full
clean.

## The SD card administration gate

SETTINGS-05 ([ADR 053](../adr/053-sd-card-administration.md), [sd-card-admin.md](sd-card-admin.md)).
`mtp_session_open()` says whether a session is open and `mtp_set_admin_busy()` installs a probe.
OpenSession marks the session, asks the probe and, when an eject, remount or format is running,
rolls the session back and answers `Device_Busy` (0x2019); no filesystem operation can then reach
FatFS under the unmount. `drv_usb_mtp.c` registers `sd_admin_busy()` as the probe and the session
as the administrator's `-EBUSY` source. An open MTP session makes those three actions fail with
`EBUSY`, and the PC keeps browsing. Covered by `tests/host/test_mtp.c`; the board half is
SETTINGS-05 AC15.

## Not yet verified

`mtp.c` is proven by `tests/host/test_mtp.c`, and `drv_usb_mtp.c` now compiles and links
against the pinned TinyUSB. Never run on a board:

1. **Descriptor.** Four IN endpoints with CDC; the interrupt endpoint's 28-byte packet.
   Enumeration on Windows (native), Linux (gvfs / `mtp-tools`) and the macOS client is the
   board run.
2. **Throughput and the task watchdog.** Each SD command runs in the TinyUSB task (priority
   5, core 1, where IDLE1 lives). A directory listing `stat`s every entry, so a very large
   directory is slow; the BRICK-01 `sd/xfer` section (5 s per command) and the 2 s sdspi
   command timeout bound each command, not the listing. If the 20 MB copy or a large
   listing trips the task watchdog, move the VFS work to a task of its own.
3. **Events.** The PC sees board-side changes on its next refresh; no ObjectAdded /
   ObjectRemoved is sent (spec scope 4, second option).
4. **RAM** on the CardPuter, above, and the stack high-water mark.
5. **Unknown-length uploads.** A SendObject whose container length is 0xFFFFFFFF ends on the
   first bulk OUT transfer shorter than the 512 bytes asked for (`mtp_rx_done`, host-tested);
   a host stream whose last transfer is exactly 512 bytes ends on the zero-length packet.
