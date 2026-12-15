Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, boards/lilygo-t-embed-cc1101/board.yaml, boards/m5stack-cardputer/board.yaml, tools/duneos-bspgen.py, tools/dbt/**, apps/**, tests/host/**, sdkconfig.defaults, mkdocs.yml, docs/dev/**, docs/user/**, docs/adr/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: SPEC-usb-04-tembed-usb-drive-safe
Priority: 1

# SPEC — SD-BUSY-01: the PC and the board share the SD card through MTP

## Context

USB-04 shows the SD card to the PC as a USB mass-storage drive (MSC). MSC hands the PC the raw sectors. The PC's FAT driver caches the FAT table and the directories, and it cannot see writes made by the board. As a consequence:
- the board has to stop using `/sd` while the PC holds the medium, otherwise the card is corrupted;
- on the T-Embed on 2026-12-14, after USB-04, an on-board task kept retrying `/sd`, and the CDC shell printed `sdmmc_read_blocks failed (0x103)` every ~2.5 s.

Owner decision (2026-12-14):
- it is not acceptable that the board cannot use its SD card while it is plugged into a PC;
- refusing device-side writes is rejected;
- free concurrent access with a "medium changed" signal is rejected because it risks corruption.

The answer is **MTP** (Media Transfer Protocol), the protocol Android phones use:
- the board stays the only owner of the FAT filesystem;
- the PC lists, reads, writes and deletes files *through* the board, by object;
- both sides use the card at the same time, with no corruption.

The pinned TinyUSB (`espressif__tinyusb` 0.19.0~3, `dependencies.lock`) ships a device MTP class: `src/class/mtp/mtp_device.h`, under `CFG_TUD_MTP`. Check that esp_tinyusb 2.2.0 lets it be enabled, through its Kconfig or a `tusb_config` override, before writing code.

Known limit, to state in the user docs:
- Windows and Linux (gvfs/libmtp, KDE) open MTP natively;
- macOS needs a third-party client (for example OpenMTP);
- the card no longer appears as a disk on the PC.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`. Never run `git restore`, `git checkout --`, `git reset` or `git rm`. Facts about ESP-IDF and TinyUSB sources outside the worktree are in `docs/dev/usb-msc-shared-spi.md` and the USB-04 spec; `managed_components/` inside the worktree can be read with the Read tool.

## Scope

1. **Investigation, recorded in `docs/dev/usb-mtp.md`:**
   - how the pinned TinyUSB MTP class is enabled with esp_tinyusb, and which callbacks it requires;
   - the composite descriptor CDC + MTP;
   - the RAM it costs on each board.

   If MTP cannot fit the CardPuter's RAM, say so in the doc and in the PR, and keep the CardPuter on its current USB mode.
2. **An MTP responder in the kernel USB driver.** It maps MTP storage objects to `/sd` through the DuneOS VFS (`opendir`/`stat`/`open`/`read`/`write`/`unlink`/`mkdir`/`rename`), never through raw sectors. It covers at least:
   - GetDeviceInfo, OpenSession, GetStorageIDs, GetStorageInfo;
   - GetObjectHandles, GetObjectInfo, GetObject, GetPartialObject;
   - SendObjectInfo, SendObject, DeleteObject.

   Every SD access goes through the SD command-stream lock and the BRICK-01 liveness sections, like any other VFS caller.
3. **MTP replaces MSC as the default USB file transfer** on the T-Embed and the CardPuter, selected in `board.yaml` (`usb.mtp`). The MSC raw-sector exposure stays available only behind an explicit `usb.msc` option, documented as "the board cannot use its SD meanwhile".

   With MTP:
   - device-side `/sd` access is never refused because of USB;
   - the `EIO`/host-owns-the-medium path of USB-04 is not active;
   - no sdmmc error appears in the console when a PC is plugged in.
4. **Change notification.** A file created or deleted by the board while a session is open reaches the PC (ObjectAdded / ObjectRemoved events), or the doc states that the PC sees it on its next refresh.
5. **Docs and ADR.**
   - A new ADR "USB file transfer is MTP, not MSC" with the corruption reasoning.
   - `docs/user/` explains how to open the board from Windows, Linux and macOS.
   - Update `docs/dev/usb-msc-shared-spi.md` and ROADMAP.

## Acceptance criteria

1. A host test of the MTP object-handle table and the VFS mapping with a fake filesystem: listing, reading a file, partial reads, creating a file, deleting it, and names with non-ASCII characters.
2. A host test that a board-side write and a host `SendObject` to different files, interleaved, both end with correct contents.
3. `flash kernel --build-only` passes for the CardPuter and the T-Embed, and `dbt test` and `make -C tests/host test` are green.
4. A pytest checks that MTP is the default in both boards' `board.yaml`, and that `usb.msc` is documented as exclusive.

## Board run (T and M, human present)

- [ ] MANUAL — The PC opens the board over MTP and copies a 20 MB file to `/sd` and back with an identical checksum.
- [ ] MANUAL — During the copy, the launcher still lists SD apps, an SD app launches, and the board writes a file under `/sd`.
- [ ] MANUAL — No sdmmc error in the CDC console, and no watchdog reboot.
- [ ] MANUAL — `reboot download`, then reflash, without touching the board.

Delivered when: merged on green CI; the board run is listed in ROADMAP §6.
