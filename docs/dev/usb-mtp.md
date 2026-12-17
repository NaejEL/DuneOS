# USB MTP: the PC and the board share the SD card

SD-BUSY-01 ([spec](https://github.com/NaejEL/DuneOS/blob/main/specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md),
[ADR 052](../adr/052-usb-file-transfer-is-mtp-not-msc.md)). The board stays the only
owner of the FAT filesystem; the PC lists, reads, writes and deletes files through it, by
object. This page records how it is built, what it costs, and, in "Not yet verified", what
the authoring run could not check.

## Layout

| File | Role |
|---|---|
| `kernel/duneos_kernel/include/duneos/mtp.h` | The responder's interface: operations, response codes, the `mtp_fs_ops_t` filesystem table, the phases a transport follows. |
| `kernel/duneos_kernel/src/drivers/usb/mtp.c` | Pure (no ESP-IDF, FreeRTOS or TinyUSB): the datasets, the operations, the write coalescing, the UTF-8 / UTF-16 strings. Host-tested by `tests/host/test_mtp.c` against an in-memory filesystem. |
| `kernel/duneos_kernel/include/duneos/mtp_index.h`, `src/drivers/usb/mtp_index.c` | MTP-02, pure and allocation-free: the object index (handle to parent and name) over caller-supplied record storage. |
| `kernel/duneos_kernel/include/duneos/mtp_identity.h` | The manufacturer, product and serial strings, shared by the USB string descriptors and the DeviceInfo dataset. |
| `kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c` | The TinyUSB side: the bulk container framing in a class driver, the POSIX-backed `mtp_fs_ops_t` over `/sd`, and the index storage (a file under `/data`, a RAM fallback). |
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

MTP-02. An MTP handle must name the same object for the whole session, so the table is not a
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
8192) at an offset that is a multiple of it. Before MTP-02 each 512-byte bulk transfer was its
own `write()`, and the first carried the 12-byte container header, so every later write
started 500 bytes past a sector and FatFS read, modified and rewrote two sectors each time
(61 KB/s measured). The buffer is internal, DMA-capable RAM. Since RAM-03 it exists only while
a SendObject is in progress: `mtp.c` takes it through the allocator it receives at `mtp_init`
(in the TinyUSB task, when SendObject starts, after the early checks) and gives it back when
the transfer ends, by success, error, cancel, device reset or bus reset. The datasets (at most
`MTP_DATASET_MAX`, 1024 B) have their own buffer, allocated when the interface is configured
and freed on bus reset. If the payload allocation fails, SendObject answers General_Error
before the file is opened (an existing file is not truncated), the object is retired, one
`klog_w` line (`alloc: no memory for the 8192 B SendObject buffer`) is written, and the session
stays usable; nothing waits. A host that retries after a refusal gets the same answer until
memory is back.

Liveness (BRICK-01): no section is added. `sd_transaction_guarded()` in `vfs.c` already wraps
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
the chip MAC as 12 hex digits (MTP-03, `mtp_usb_serial_from_mac`; `000001` only if the efuse MAC cannot be read, and on boards flashed before). The model used to be "DuneOS" while the product string was "DuneOS Storage".

### What the host cannot do

Rename, move and object properties are not offered: a file manager that renames through
SetObjectPropValue will say so. Names over 63 UTF-8 bytes are not listed, names with `/`,
`\`, control characters, `.` or `..` are refused at SendObjectInfo (the PC cannot escape
`/sd`). Objects are limited to 4 GiB - 1.

### `dbt` as a libmtp client

`dbt deploy`, `flash sd`, `buildall` and `system deploy` take `--mtp` (DEPLOY-01) and push the
SD tree with libmtp through ctypes (`tools/dbt/mtp_libmtp.py`, the policy in
`tools/dbt/sdtarget.py`). It uses only operations listed above: folders are created with
SendObjectInfo, a file is replaced by DeleteObject then SendObject (there is no rename and no
SetObjectPropValue), and the skip manifest `/.dbt-deploy.json` is an ordinary file on the card.
The responder's limits show up there: a name over 63 bytes fails that file, a folder of more
than 255 children is refused, and a board flashed before MTP-03 reports the serial `000001`, so two such boards are
told apart by `bus:devnum` only. A first push ran at about 7 files per second (674 files in
94 s). The user page is [Putting apps on the SD card from your PC](../user/deploying.md).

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
`osal_mutex_t` / `osal_queue_t` clash with the DuneOS OSAL's, so the write buffer comes from
`heap_caps_aligned_alloc` directly.

## The RAM it costs

Measured from the T-Embed build (`xtensa-esp32s3-elf-size` on the objects; the CardPuter
links the same files, see "Builds"). SD-BUSY-01 was 2214 B BSS and 5376 B heap.

- BSS: 2786 bytes in `drv_usb_mtp.o` (the index state with its two 512-byte bitmaps and two
  256-byte chain-head tables, the two 512-byte bulk buffers, the transport state); `mtp.o`
  and `mtp_index.o` have none. Flash: about 14.2 KB of code (`mtp.o` 8441 + `mtp_index.o`
  1591 + `drv_usb_mtp.o` 4165).
- Heap: one 1024-byte dataset buffer, allocated when the host configures the interface and
  freed on bus reset, plus the 8192-byte write buffer for the length of each SendObject only
  (RAM-03; it was allocated at configuration and held until bus reset). It replaces the
  5376-byte table. In the fallback case (no `/data`) a
  5376-byte RAM index is added for the length of a session.
- The TinyUSB task stack goes from esp_tinyusb's 4096 to `DRV_USB_MTP_TASK_STACK` (8192):
  4 KB more, taken at `tinyusb_driver_install()`.
- Descriptor: 4 IN endpoints with CDC + MTP (CDC notification, CDC data, MTP data, MTP
  event); the ESP32-S3 has 5 IN endpoints including EP0.

BSS + heap is 10978 bytes against 7590: +3388 bytes, under the 4 KiB bound the spec set
(+8764 in the fallback case, which only an older partition table reaches). With the task
stack, about 15 KB of internal RAM on either board. The CardPuter has no PSRAM and its
internal RAM is the scarce resource (ADR 008, ADR 012 budget): that is the figure to weigh
there. `CONFIG_DUNEOS_MTP_WRITE_BUF` is the lever (down to 1024 bytes, at the price of
write speed). Free heap at runtime on the CardPuter is a board run.

### The task stack budget

All MTP work (VFS, FatFS, sdspi) runs on the TinyUSB task. Its depth is bounded by
construction: `del_tree` is iterative (one path buffer edited in place, one `first_t`
listing frame of about 270 bytes, whatever the tree depth, `MTP_MAX_DEPTH` 8), the
longest frames are `vfs_list` (a 451-byte path buffer plus `struct stat`) under the
`del_tree` frame, and the `MTP_PATH_MAX` (192) buffers of the operations. That is about
1.3 KB of DuneOS frames before FatFS, which with its long-file-name buffers and the VFS
layers takes the rest: 4096 was too little, 8192 keeps the margin. MTP-02 adds index I/O on
this task: LittleFS frames, including the deep `lfs_bd_crc` to `esp_partition_read` chain that
overflowed `main_task` in LEG-37, plus a record or two on the stack of the operation
(`mtp_rec_t` 84 bytes, `MTP_PATH_MAX` 192). A measured high-water mark is a board run
(`uxTaskGetStackHighWaterMark` of the `usbd` task); the end-of-stack watchpoint
(`CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK`) is armed.

## Builds

`dbt flash kernel --build-only` built clean for the T-Embed (`lilygo-t-embed-cc1101`, the
board `.duneos_board` names). The CardPuter could not be built in the same cycle: `dbt flash
kernel` has no `--board` option and switching boards means rewriting `.duneos_board`, which
the cycle may not do. Its `board.yaml` generates the same `CONFIG_DUNEOS_DRV_USB_MTP=y` +
`CONFIG_DUNEOS_DRV_USB_CDC=y` fragment and takes the same two source files; a build there
is the first thing to run after `echo m5stack-cardputer > .duneos_board`, bspgen and a full
clean.

## The SD card administration gate

SETTINGS-05 ([ADR 055](../adr/055-sd-card-administration.md), [sd-card-admin.md](sd-card-admin.md)).
`mtp_session_open()` says whether a session is open and `mtp_set_admin_busy()` installs a probe.
OpenSession marks the session, asks the probe and, when an eject, remount or format is running,
rolls the session back and answers `Device_Busy` (0x2019); no filesystem operation can then reach
FatFS under the unmount. `drv_usb_mtp.c` registers `sd_admin_busy()` as the probe and the session
as the administrator's `-EBUSY` source. An open MTP session makes those three actions fail with
`EBUSY`, and the PC keeps browsing. Covered by `tests/host/test_mtp.c`; the board half is
SETTINGS-05 AC15.

## Board run 2026-12-15

First board run, on `main` c7a27f7 (SD-BUSY-01), a PC on USB, a card with about 755 files. It
found the defects MTP-02 fixes:

- **0x2009 after an enumeration.** The 64-slot RAM table evicted entries once full, so a
  handle the PC had just been given answered InvalidObjectHandle: libmtp `mtp-getfile` after a
  full enumeration failed even for `/board.info`.
- **gvfs EIO** after browsing three icon directories, same cause.
- **Throughput.** SendObject 61 KB/s; read 270 KB/s on the T-Embed and 201 KB/s on the
  CardPuter. The cause of the write figure was read from the code (unaligned 512-byte
  writes), not measured.
- **PTP warning.** `mtp-detect` printed "no MTP vendor extension ... PTP": VendorExtensionID 0.
- **gvfs URL.** `mtp://DuneOS_DuneOS_Storage_000001/` did not open (the model in DeviceInfo
  was "DuneOS", the USB product "DuneOS Storage") while `mtp://[usb:003,013]/` did.

## Board run (MTP-02)

To be filled by the orchestrator, on both boards, PC on USB, headless, a card of about 755
files or more (ICONS-02 icon cache, 11 themes). The ten items are the spec's *Delivered when*.

| # | Check | CardPuter | T-Embed |
|---|---|---|---|
| 1 | Kernel builds, no new warning in the MTP files | | |
| 2 | CDC + MTP; `mtp-detect`: no PTP warning, VendorExtensionID 6, model "DuneOS Storage" | | |
| 3 | `mtp-files` then `mtp-getfile` on `/board.info` and 3 icons of 3 themes: no 0x2009, SHA-256 match | | |
| 4 | gvfs: 3 icon directories, `/board.info`, `/apps`: no EIO | | |
| 5 | `gio mount mtp://DuneOS_DuneOS_Storage_000001/` opens (known limitation if not; workaround `mtp://[usb:B,D]/`) | | |
| 6 | 20 MiB SendObject and GetObject, same SHA-256; write >= 150 KB/s, read >= 90 % of 270 / 201 KB/s | | |
| 7 | Board writes under `/sd` and launches an SD app during the transfer: no sdmmc error, no watchdog or liveness reboot | | |
| 8 | `usbd` stack high-water mark after 3 to 6; watchpoint silent | | |
| 9 | Free internal heap, session open, before and during a transfer | | |
| 10 | `reboot download` and reflash without touching the board | | |

## Board run (DEPLOY-01)

Not run yet. To record, on the CardPuter and the T-Embed in MTP mode with no target
argument: (1) `python3 tools/dbt.py system deploy` sends the whole profile SD tree, 0 failed,
exit 0, with its time; (2) a second identical run sends 0 and skips every file; (3) after one
rebuilt app, a run sends exactly the changed files; (4) after a reboot the launcher lists and
launches the deployed SD apps; (5) with a `usb.msc` build, `dbt system deploy` with no
argument finds the MSC drive and writes to it.

## Not yet verified

Verified on 2026-12-15 (SD-BUSY-01 board run): enumeration of CDC + MTP, a file round trip, and
no task watchdog during a transfer. Left, and what the MTP-02 board run above must confirm:

1. **Handles and identity.** That the index holds on 755+ objects with libmtp and gvfs, that
   libmtp does not try an MTP-only operation after the vendor extension, and the gvfs URL.
2. **Throughput and the liveness budget.** An 8 KiB write is one CMD25 of 16 blocks, 4 s at the
   SD-spec worst case against the 5 s `sd/xfer` section; a slow card is the risk. A directory
   listing `stat`s every entry, so a very large directory is slow. The first enumeration writes
   one record per object to LittleFS, with the flash cache disabled during erases: it may
   stall USB servicing.
3. **Events.** The PC sees board-side changes on its next refresh; no ObjectAdded /
   ObjectRemoved is sent (spec scope 4, second option).
4. **RAM** on the CardPuter, above, and the stack high-water mark with the index I/O.
5. **Unknown-length uploads.** A SendObject whose container length is 0xFFFFFFFF ends on the
   first bulk OUT transfer shorter than the 512 bytes asked for (`mtp_rx_done`, host-tested);
   a host stream whose last transfer is exactly 512 bytes ends on the zero-length packet.
6. **Descriptor** on Windows (native) and the macOS client: only Linux (gvfs / `mtp-tools`)
   has run.
