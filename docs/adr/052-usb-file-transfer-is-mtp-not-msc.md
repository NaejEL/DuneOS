# ADR 052 — USB file transfer is MTP, not MSC

**Status:** Proposed · 2026-12-15 — accepted once SD-BUSY-01's board run (SPEC-sd-busy-01, "Board run") is recorded.

## Context

USB-04 showed the SD card to the PC as a USB mass-storage drive (MSC). MSC hands the PC the card's raw sectors. The PC's FAT driver caches the FAT table and the directories and cannot see what the board writes. Two writers on one FAT corrupt it, so the only safe rule under MSC is that the board stops using `/sd` while the PC holds the medium. USB-04 implemented that rule (`msc_guard.c`, device-side SD commands refused from the host's first sector transfer until the bus is gone) and it showed on the T-Embed on 2026-12-14: an on-board task kept retrying `/sd` and the CDC shell printed `sdmmc_read_blocks failed (0x103)` every ~2.5 s.

Owner decision, 2026-12-14: a board that cannot use its SD card while plugged into a PC is not acceptable; refusing device-side writes is rejected; free concurrent access with a "medium changed" signal is rejected because it risks corruption.

## Decision

**The board is the only owner of the FAT filesystem; the PC reaches it by object, over MTP.** An MTP responder in the kernel USB driver maps MTP storage objects to `/sd` through the DuneOS VFS (`opendir`/`stat`/`open`/`read`/`write`/`unlink`/`mkdir`), never through raw sectors. Every SD access therefore takes the SD command-stream lock and the BRICK-01 liveness sections like any other VFS caller, and a board-side write and a PC transfer are two ordinary VFS users of one filesystem.

**Corruption reasoning.** There is one FAT driver, the board's FatFS, and it sees every write: the PC never caches the filesystem structures because it never sees them, only objects (names, sizes, bytes). A write from the PC is a `write()` on the board; a write from an app is a `write()` on the board; FatFS serialises them. The failure MSC has, two caches of one on-disk structure, does not exist.

**Split.** `mtp.c` is pure (no ESP-IDF, no FreeRTOS, no TinyUSB): the object-handle table, the datasets, the operation set and the mapping onto an injected filesystem (`mtp_fs_ops_t`), host-tested by `tests/host/test_mtp.c`. `drv_usb_mtp.c` is the transport: the bulk container framing on a TinyUSB class driver, and the POSIX-backed `mtp_fs_ops_t`. Everything runs in the TinyUSB task.

**Default and opt-in.** `board.yaml` `usb.mtp` is the default on the T-Embed and the CardPuter (`CONFIG_DUNEOS_DRV_USB_MTP`). `usb.msc` stays available as an explicit option for a board that wants the card as a plain disk, is exclusive with `usb.mtp` (bspgen refuses both), and is documented as "the board cannot use its SD meanwhile". With MTP the `EIO`/host-owns-the-medium path of USB-04 is not active: no probe is registered, device-side `/sd` access is never refused because of USB.

**Operations.** GetDeviceInfo, OpenSession, CloseSession, GetStorageIDs, GetStorageInfo, GetNumObjects, GetObjectHandles, GetObjectInfo, GetObject, GetPartialObject, SendObjectInfo, SendObject, DeleteObject (a folder is deleted recursively). Not offered: rename/move, object properties, events. The PC sees a change made by the board on its next refresh; the responder re-lists a directory on every GetObjectHandles, so the table follows the card, and a handle whose file vanished answers InvalidObjectHandle.

## Consequences

- The card no longer appears as a disk on the PC. Windows and Linux (gvfs/libmtp, KDE) open MTP natively; macOS needs a third-party client such as OpenMTP. Documented in `docs/user/usb-file-transfer.md`.
- Throughput is per-object through FatFS, not raw sectors; the 20 MB copy in the board run is the first measurement.
- RAM: one 64-entry handle table (about 5 KB) allocated when the host configures the interface and freed on bus reset, plus the responder's dataset buffer and two 512 B bulk buffers in BSS. The figure on each board is to be measured on the CardPuter (no PSRAM) before release.
- Limits: names up to 63 UTF-8 bytes are listed (longer ones are skipped), a directory listing is bounded by the handle table, an object is at most 4 GiB - 1 (FAT32).
- The MSC code (`drv_usb_msc_io.c`, `msc_guard.c`, `docs/dev/usb-msc-shared-spi.md`) stays, behind `usb.msc`.

## Alternatives rejected

- **MSC with the board refusing `/sd`** (USB-04): the board cannot use its SD while plugged in.
- **MSC with concurrent access and a medium-changed signal**: the PC's cached FAT is still stale between the board's write and the PC's re-read; risks corruption.
- **MSC with the board refusing device-side writes only**: reads of a card the PC is rewriting still return torn structures, and the owner rejected refusing writes.
