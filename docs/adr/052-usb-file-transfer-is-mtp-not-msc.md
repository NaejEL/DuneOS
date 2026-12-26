# ADR 052 — USB file transfer is MTP, not MSC

**Status:** Proposed · 2026-12-15 — accepted once SD-BUSY-01's board run (SPEC-sd-busy-01, "Board run") is recorded.

## Context

USB-04 showed the SD card to the PC as a USB mass-storage drive (MSC). MSC hands the PC the card's raw sectors. The PC's FAT driver caches the FAT table and the directories and cannot see what the board writes. Two writers on one FAT corrupt it, so the only safe rule under MSC is that the board stops using `/sd` while the PC holds the medium. USB-04 implemented that rule (`msc_guard.c`, device-side SD commands refused from the host's first sector transfer until the bus is gone) and it showed on the T-Embed on 2026-12-14: an on-board task kept retrying `/sd` and the CDC shell printed `sdmmc_read_blocks failed (0x103)` every ~2.5 s.

Owner decision, 2026-12-14: a board that cannot use its SD card while plugged into a PC is not acceptable; refusing device-side writes is rejected; free concurrent access with a "medium changed" signal is rejected because it risks corruption.

## Decision

**The board is the only owner of the FAT filesystem; the PC reaches it by object, over MTP.** An MTP responder in the kernel USB driver maps MTP storage objects to `/sd` through the DuneOS VFS (`opendir`/`stat`/`open`/`read`/`write`/`unlink`/`mkdir`), never through raw sectors. Every SD access therefore takes the SD command-stream lock and the BRICK-01 liveness sections like any other VFS caller, and a board-side write and a PC transfer are two ordinary VFS users of one filesystem.

**Corruption reasoning.** There is one FAT driver, the board's FatFS, and it sees every write: the PC never caches the filesystem structures because it never sees them, only objects (names, sizes, bytes). A write from the PC is a `write()` on the board; a write from an app is a `write()` on the board; FatFS serialises them. The failure MSC has, two caches of one on-disk structure, does not exist.

**Split.** `mtp.c` is pure (no ESP-IDF, no FreeRTOS, no TinyUSB): the datasets (the object index is `mtp_index.c`, MTP-02), the operation set and the mapping onto an injected filesystem (`mtp_fs_ops_t`), host-tested by `tests/host/test_mtp.c`. `drv_usb_mtp.c` is the transport: the bulk container framing on a TinyUSB class driver, and the POSIX-backed `mtp_fs_ops_t`. Everything runs in the TinyUSB task.

**Default and opt-in.** `board.yaml` `usb.mtp` is the default on the T-Embed and the CardPuter (`CONFIG_DUNEOS_DRV_USB_MTP`). `usb.msc` stays available as an explicit option for a board that wants the card as a plain disk, is exclusive with `usb.mtp` (bspgen refuses both), and is documented as "the board cannot use its SD meanwhile". With MTP the `EIO`/host-owns-the-medium path of USB-04 is not active: no probe is registered, device-side `/sd` access is never refused because of USB.

**Operations.** GetDeviceInfo, OpenSession, CloseSession, GetStorageIDs, GetStorageInfo, GetNumObjects, GetObjectHandles, GetObjectInfo, GetObject, GetPartialObject, SendObjectInfo, SendObject, DeleteObject (a folder is deleted recursively). Not offered: rename/move, object properties, events. The PC sees a change made by the board on its next refresh; the responder re-lists a directory on every GetObjectHandles, so the index follows the card, and a handle whose file vanished answers InvalidObjectHandle for good.

## Consequences

- The card no longer appears as a disk on the PC. Windows and Linux (gvfs/libmtp, KDE) open MTP natively; macOS needs a third-party client such as OpenMTP. Documented in `docs/user/usb-file-transfer.md`.
- Throughput is per-object through FatFS, not raw sectors; the 20 MB copy in the board run is the first measurement.
- RAM: since MTP-02 (addendum below) an 8 KiB payload buffer allocated when the host configures the interface and freed on bus reset, plus the index bitmaps and two 512 B bulk buffers in BSS (the 64-entry handle table of SD-BUSY-01 is gone). The figure on each board is to be measured on the CardPuter (no PSRAM) before release.
- Limits: names up to 63 UTF-8 bytes are listed (longer ones are skipped), a directory listing is bounded by the 1 KB dataset (255 children) and the index capacity, an object is at most 4 GiB - 1 (FAT32).
- The MSC code (`drv_usb_msc_io.c`, `msc_guard.c`, `docs/dev/usb-msc-shared-spi.md`) stays, behind `usb.msc`.

## Alternatives rejected

- **MSC with the board refusing `/sd`** (USB-04): the board cannot use its SD while plugged in.
- **MSC with concurrent access and a medium-changed signal**: the PC's cached FAT is still stale between the board's write and the PC's re-read; risks corruption.
- **MSC with the board refusing device-side writes only**: reads of a card the PC is rewriting still return torn structures, and the owner rejected refusing writes.

## Addendum 2026-12-15 (MTP-02): handle index, write coalescing, vendor extension

The first board run found that the 64-slot RAM table evicted handles the host still held (0x2009 after a full enumeration, EIO in gvfs), that SendObject ran at 61 KB/s, and that libmtp took the board for plain PTP. Three decisions follow; the interface this ADR describes is otherwise unchanged.

- **The handle table is an index in `/data/.mtp/index`, not RAM.** A record (parent, name, kind, two chain links, 84 bytes) is written once, at the slot its handle names, and never rewritten, so the file grows only at its end (LittleFS rewrites the tail of a file for a write in its middle). Retired objects and the listing under way are two RAM bitmaps. Handles are issued upward and the counter survives sessions within a boot: no handle is ever reused, and one from an earlier session never resolves. Identity is (parent, name); a name seen absent and back is a new object. Past the capacity (`CONFIG_DUNEOS_MTP_IDX_OBJECTS`, 4096) objects are not listed and SendObjectInfo answers Store_Full: nothing is evicted. `/data` is on LittleFS in the internal flash, outside the store the PC sees, so it costs no RAM; when it is absent a 64-record RAM store takes over with the same rules. `/tmp` was rejected (heap chunks, the same RAM as a table), and a hidden file on `/sd` (it would sit inside the exported store).
- **SendObject payload is written in whole 8 KiB blocks at aligned offsets** (`CONFIG_DUNEOS_MTP_WRITE_BUF`), so FatFS no longer reads and rewrites two sectors per 512-byte transfer. The buffer is also the dataset buffer. An 8 KiB write is one CMD25 of 16 blocks, 4 s at the SD-spec worst case, inside the existing 5 s `sd/xfer` section of `vfs.c`; no liveness section wraps a whole write (BRICK-01).
- **DeviceInfo advertises VendorExtensionID 6**, `microsoft.com: 1.0;`, version 100, and takes its manufacturer, model and serial from the USB string descriptors (`mtp_identity.h`), so libmtp and gvfs build the same name from both. `mtp.h` is a kernel-internal header: no `DUNEOS_ABI_VERSION` change.

## Addendum 2026-12-15 (DEPLOY-01): `dbt` writes the card over MTP

gvfs-mtp accepts only whole-file pushes and `cp` needs open-for-write and set-attributes, so `dbt system deploy <gvfs path>` stopped at the first file. Three PC-side decisions follow; the responder and the ABI are unchanged.

- **libmtp through ctypes, loaded lazily.** `tools/dbt/mtp_libmtp.py` declares the three libmtp structures and the calls it needs; importing it never fails without libmtp, and `--mtp` then exits with an install hint. No pip dependency. Windows has no libmtp: `--mtp` is refused there with a pointer to a card reader or the `usb.msc` build, and a WPD backend is a follow-up.
- **Replace is delete, then send.** The responder has no rename and no SetObjectPropValue. The window between the two leaves the file missing if the send fails; the failure is counted and the run exits non-zero, and the next run sends it again.
- **The skip manifest lives on the card** (`/.dbt-deploy.json`: size and SHA-256 per file), not on the PC: every board has the serial `000001`, so a PC-side cache cannot tell two boards apart. A matching entry is trusted only when the object exists on the card with the same size; `--force` ignores it. `init.yaml` is always rewritten. The manifest is never part of the staged tree, so `sd.zip` does not contain it.

Target resolution with no argument is board first, then a DuneOS MSC volume, then a mounted volume holding the manifest, then `.duneos_sd`; two matches of one kind are refused.

## Addendum 2026-12-24 (SERIAL-RX-01): a board with no USB device controller

The plain ESP32 behind a CP2104 (M5Stack Core) has neither MTP nor MSC, so its card cannot appear on the PC. This ADR's decision is unchanged for every board with USB file transfer; the Core gets a third target in `dbt`, which writes the card through the serial shell.

- **`rb` and `rx` on the board.** The shell exports `TTY`; the two commands put that device in raw mode, receive YMODEM (`rb`, exact length, folders) or XMODEM (`rx`), write `<name>.part` and rename it after the last block, so a stop leaves no half-written file. A serial shell watches for Ctrl-C only while `ISIG` is set, so a transfer is not read by the shell.
- **One session per run, at 460800.** XMODEM alone costs about 1.5 s per file; a YMODEM batch about 0.1 s. The line goes back to 115200 in the same typed command. If nothing answers at 460800 the board is cancelled there and the batch is asked again at 115200.
- **Checked by `sha256sum`.** A mismatch is removed and sent once more, then reported failed; the deploy manifest and removal behave as for MTP. `dbt` names only paths it writes or records and never lists a card folder.
- **Chosen by the board, never by what is plugged in.** A board with `console: uart` and no `usb.mtp` or `usb.msc` goes to the serial shell, so a CardPuter on the bus is never written with the Core's tree.

## Addendum 2026-12-24 (PORT-P4-11): the Guition's connector

The Guition JC4880P443C (ESP32-P4) gets the same file transfer and shell on the one connector it is flashed through; its second, high-speed connector is unused by decision. The responder, the class driver and the ABI are unchanged. What differs is the PHY.

- **The connector is on PHY 0**, where USB-Serial/JTAG sits by default; the full-speed OTG controller is on PHY 1. `board.yaml` states it (`usb.otg_port`: `speed: full`, `phy: 0`), and bspgen refuses any other value, the key on another chip, `mode: otg` on a P4 without it, and another section on GPIO24 or GPIO25. The TinyUSB code runs on the full-speed controller after the selector in the low-power domain swaps the two units.
- **The selector survives a software reset**, so a restart that does not give PHY 0 back leaves the PC with a dead device. Every restart the driver asks for therefore goes through one function that detaches from the bus, gives PHY 0 back and only then resets (`esp_restart()` reaches it through a shutdown handler), and the boot gives the default mapping back before any other USB action, for the resets no code runs before. The chosen reset is the whole digital system, not the CPUs only, so the OTG controller restarts too.
- **A second personality with a shell.** `usbmode jtag`, `reboot download` and a crash guard restart into USB-Serial/JTAG on PHY 0, where `jtag_shell` answers. The forced-download bit of the ROM is not used: esptool resets a chip that is on USB-Serial/JTAG into the ROM by itself, so nothing persistent can trap the board there. The crash guard is a count in a retained word: two boots in a row that ended within ten seconds of the PHY being taken make the next boot mode B. A liveness reboot keeps the count, whichever task starts it: the checker, or the timer or the app itself when a stop waits on a kernel section with no progress ([ADR 060](060-stop-is-a-request.md), STOP-FORCE-01). A commissioning build (`kconfig/sdkconfig.usb-fallback`, never shipped) adds a 30 s host limit and a low-power watchdog at 60 s; the shipped build has no time limit, since a board started on a battery or a charger has no host.
- **Rejected:** keeping `console: usb_jtag` beside TinyUSB (two owners of one PHY at once); `usb.msc` on this board (the raw-sector path assumes a shared SPI bus).

