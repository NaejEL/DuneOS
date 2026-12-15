# SPEC — SETTINGS-05: SD card panel (card info, eject, remount, format)

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/vfs.h, kernel/duneos_kernel/src/sd_admin.c, kernel/duneos_kernel/include/duneos/sd_admin.h, kernel/duneos_kernel/include/duneos/sd_ioctl.h, kernel/duneos_kernel/src/drivers/storage/drv_sdctl.c, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c, kernel/duneos_kernel/src/drivers/usb/mtp.c, kernel/duneos_kernel/include/duneos/mtp.h, kernel/duneos_loader/src/loader.c, apps/user/settings/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_sd_admin.c, tests/host/test_settings_model.c, tests/host/test_fs_perm.c, tests/host/test_mtp.c, tools/dbt/tests/test_sd_admin_source.py, docs/adr/055-sd-card-administration.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/dev/sd-card-admin.md, docs/dev/usb-mtp.md, docs/dev/usb-msc-shared-spi.md, docs/dev/port-inventory.md, docs/user/sd-card.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-settings-05-sd-card-panel.md
Depends on: SPEC-settings-01-settings-app, SPEC-sd-01-shared-spi-cs, SPEC-usb-04-tembed-usb-drive-safe, SPEC-sd-busy-01-quiet-sd-while-host-owns
Priority: 3
Delivered when: the two-board hardware run (CardPuter + T-Embed) listed in ROADMAP §6 "Pending board runs" passes
Verified: factory-run-20261215-033204

## Context

- **The SD mount happens once, at boot.** `duneos_vfs_mount_sd()` (`vfs.c:314-398`) creates the command-stream lock, drives the sibling chip-selects high (SD-01, `:326-341`) and calls `spi_bus_initialize` **unconditionally** (`:352`). It then mounts with `format_if_mount_failed = false`, `max_files = 8` and `allocation_unit_size = 16 KiB` (`:366-370`), and calls `register_mount("/sd")` (`:391`). Nothing exports an unmount, remount, format or card-info call. The mount registry (`:53-75`) can add entries but cannot remove them. A second `duneos_vfs_mount_sd()` would therefore fail with `ESP_ERR_INVALID_STATE` from `spi_bus_initialize` and would register `/sd` a second time.
- **The SPI bus.** On the T-Embed the SD mount owns SPI2's init, and the display and CC1101 only attach to it. `spi_bus_free` is called only under `#if !DUNEOS_SD_BUS_SHARED` (`vfs.c:378-386`, `:593-595`). See `docs/dev/usb-msc-shared-spi.md` and `tools/dbt/tests/test_bspgen_shared_spi_bus.py`. `test_bspgen_sd_sibling_cs.py:124-128` reads the body of `duneos_vfs_mount_sd` and requires the CS deselect to come before `spi_bus_initialize(`.
- **What apps can query today:** `duneos_fs_info` (`vfs.c:79`, which uses `esp_vfs_fat_info` for `/sd`) and `duneos_vfs_sd_available` (`symbols.c:347-349`). `duneos_vfs_get_sd_card()` returns `s_card`, which carries `csd.capacity`, `csd.sector_size` and `cid.name` (`vfs.c:392-396`).
- **Open-fd tracking is per slot, not per path.** `duneos_supervisor_track_fd` keeps a 64-bit `fd_mask` for the calling slot (`supervisor.c:1846-1862`). It is fed by the `open`/`close`/`dup`/`dup2` wrappers in `api.c:92-124` and `symbols.c:107-168`. `opendir` (`symbols.c:138`) is not tracked, and neither are fds opened by pthread children or by the kernel itself: the loader, and MTP's `vfs_open` (`drv_usb_mtp.c:84-88`), which calls plain `open()`.
- **USB MSC (`usb.msc`, the explicit opt-in).** Host ownership is `duneos_msc_host_t` (`msc_guard.c:28-36`), probed through `duneos_vfs_sd_set_host_probe` (`drv_usb.c:232-239`, `:379`). `duneos_vfs_path_busy()` (`vfs.c:401`) exists, but no wrapper calls it yet (USB-04 open item Q3). The MSC storage is registered with the `s_card` pointer taken at boot (`drv_usb.c:361-374`).
- **USB MTP (SD-BUSY-01, the default).** `mtp_t.session` (`mtp.h:123`) lives in the file-static `s_mtp` (`drv_usb_mtp.c:168`) and has no accessor. The responder runs in the TinyUSB task and reaches `/sd` through the VFS (`drv_usb_mtp.c:34`, `:52-136`). `mtp_reset` closes what is open and forgets the session (`mtp.h:149-151`).
- **Settings (SETTINGS-01).** The app is in flash in every profile (`test_assets_sd.py:400`). Its panels are listed in `settings_model.h:16-27`. A panel action and a confirmation use `open_menu`/`ui_action_menu`, and Restart is the confirmation precedent (`settings.c:475-562`). The manifest declares `permissions: 805` and "no FS_WRITE" (`duneos.yaml:5-7`), `heap_size: 8192`, and `SM_APP_VERSION` must equal the manifest version (`settings_model.h:12-14`).
- **ABI and versions.** `DUNEOS_ABI_VERSION 5` and `DUNEOS_VERSION_STRING "0.5.0"`, whose minor number equals the ABI (`abi.h:33-38`). Adding a `/dev` node with ioctls changes neither the API table nor the symbol table. `ioctl` and `strerror` are already exported (`symbols.c:234`, `:307`).
- **Other `/sd` users.** `logd` picks `/sd/log` once at start and runs `mkdir` only then (`logd.c:169-172`). `iconcache` writes `/sd/share/icons`.

## Design (what is required, not how)

1. **Interface: a `/dev/sdctl` node with ioctls** (ADR-neutral on the ABI: no new symbol, no `duneos_api_t` change, no `DUNEOS_ABI_VERSION` bump). The header is `kernel/duneos_kernel/include/duneos/sd_ioctl.h` and uses fixed-width fields only. The node exists only when `DUNEOS_HAS_SD` is 1. It defines four requests:
   - `SDCTL_GET_INFO` fills a struct with:
     - `state`: mounted, ejected, or no card.
     - `card_bytes`, from the CSD.
     - `fs_total` and `fs_free`.
     - `fat_type`: 12, 16 or 32, or 0 when unknown.
     - `label`, up to 11 chars, NUL-terminated, empty when none.
     - `card_name`, from the CID.
     - `open_handles`: the ledger count.
     - `usb` flags: MSC host owns the medium, MTP session open, `usb.msc` storage registered.

     While the USB host owns the medium, the call issues no SD command, and the FS fields are 0.
   - `SDCTL_EJECT`, `SDCTL_REMOUNT` and `SDCTL_FORMAT` return 0 or -1 with `errno` set.
2. **Permissions.**
   - `fs_perm.c` `dev_node_perm()` gets a `sdctl` row that requires `DUNEOS_PERM_FS_READ` to open the node.
   - `EJECT`, `REMOUNT` and `FORMAT` also require FS_WRITE at call time: the driver asks `duneos_supervisor_fs_permit()` with a mutation op on `/sd` and fails with `EACCES` otherwise.
   - The row is added to the ADR 047 table and to `test_dev_nodes`.
3. **The `/sd` handle ledger and the checks** go in a pure unit, `kernel/duneos_kernel/src/sd_admin.c` + `include/duneos/sd_admin.h`, with no ESP-IDF or FreeRTOS. It must be host-testable.
   - **Ledger.** The unit counts open `/sd` file fds and directory handles kernel-wide. It is fed by:
     - the app-facing wrappers in `api.c` and `symbols.c`: `open`, `close`, `dup`, `dup2`, `opendir`, `closedir`;
     - the loader's read of an image on `/sd`.

     The ledger is global, so fds opened by pthread children count too.
   - **No window.** An open that began before an admin operation's check is counted. One that begins while an operation runs fails with `EBUSY` until the operation ends.
   - **Checks.** The unit has a decision function: (op, state) → 0 / -errno. The order and values are:

     | Condition | Result |
     | --- | --- |
     | Caller lacks FS_WRITE | `-EACCES` |
     | No volume mounted (eject/format) | `-ENODEV` |
     | Already mounted (remount) | `-EALREADY` |
     | `usb.msc` storage registered, or the MSC host owns the medium | `-EBUSY` |
     | MTP session open | `-EBUSY` |
     | Ledger count > 0 | `-EBUSY` |
     | Another admin operation in progress | `-EBUSY` |
4. **Eject** unmounts the FAT volume through ESP-IDF's `esp_vfs_fat_sdcard_unmount`. It removes `/sd` from the mount registry, sets `duneos_vfs_sd_available()` to false, and leaves `duneos_vfs_get_sd_card()` returning NULL. It **never calls `spi_bus_free` on any board**: the bus stays initialised, and the SD device is the only one detached.
   - **Remount** performs the boot mount again without re-initialising a bus that is already up. On success `/sd` appears exactly once in the registry.
   - **Format** formats the mounted volume as FAT through ESP-IDF's FAT format entry (`esp_vfs_fat_sdcard_format`, which wraps FatFS `f_mkfs`; the Builder confirms the v6.0.1 name), using the mount's 16 KiB allocation unit. Afterwards `/sd` stays mounted and empty.
5. **MTP.**
   - `mtp.h`/`mtp.c` expose whether a session is open, and `drv_usb_mtp.c` exposes that to the kernel.
   - While an admin operation runs, an MTP OpenSession is answered `Device_Busy` (0x2019) and no MTP filesystem op reaches FatFS.
   - The check and the "operation in progress" flag are atomic with respect to the TinyUSB task.
6. **Settings panel UX.**
   - A new panel, "SD card", is visible when `/dev/sdctl` exists (a runtime source, ADR 024) and hidden otherwise. It is visible even when ejected or when there is no card.
   - Rows: State, Card, Size, Free, Type (`FAT32`…), Label, Open files, USB (`idle` / `MTP session` / `host owns`).
   - VALIDATE or MENU opens an action menu: `Eject` and `Format…` when mounted, `Remount` when ejected or when there is no card.
   - `Format…` opens a second confirmation menu titled with the card size and "erases everything". VALIDATE confirms, BACK cancels, which is the Restart pattern. A "Formatting…" line is drawn before the call blocks.
   - On failure the status line shows `<Action> failed: <strerror(errno)>`, plus `(N files open)` on `EBUSY` with a ledger count. On success the panel refreshes from `SDCTL_GET_INFO`.
   - The pure parts go in `settings_model.c`: panel visibility, actions per state, FAT type text and the failure message.
   - The manifest gains FS_WRITE (`permissions: 869`), with the comment fixed. The version is bumped in `duneos.yaml` and in `SM_APP_VERSION` together.

## Scope

- Kernel: `sd_admin.c` (pure), `drv_sdctl.c`, the `vfs.c` eject/remount/format/info and registry removal, the wrapper and loader ledger hooks, the `fs_perm.c` row, and the MTP session accessor and busy gate.
- Settings: the SD card panel.
- Tests:
  - host: `test_sd_admin.c` (new); extensions to `test_settings_model.c`, `test_fs_perm.c` and `test_mtp.c`;
  - pytest: `test_sd_admin_source.py`.
- Docs:
  - ADR 055 (the `/dev/sdctl` decision, ABI-neutral);
  - `docs/dev/sd-card-admin.md`, `docs/user/sd-card.md` and both nav entries in `mkdocs.yml`;
  - the ADR 047 row;
  - the `usb-mtp.md` and `usb-msc-shared-spi.md` notes;
  - the `port-inventory.md` entries for the new ESP-IDF touchpoints;
  - `ROADMAP.md`: §4sexies SETTINGS-05 → `[~]`, plus a §6 row;
  - a `CHANGELOG.md` entry;
  - `CLAUDE.md`: ADR count 53→54 everywhere it appears, and `/dev/sdctl` in the node list.

## Acceptance criteria

- [ ] AC1 — `kernel/duneos_kernel/include/duneos/sd_ioctl.h` defines `SDCTL_GET_INFO`, `SDCTL_EJECT`, `SDCTL_REMOUNT` and `SDCTL_FORMAT`, and the info struct with every field in Design §1, using fixed-width types only. Verified by reading the file. `test_sd_admin.c` asserts the struct size with `_Static_assert`.
- [ ] AC2 — `abi.h` is unchanged: `DUNEOS_ABI_VERSION 5`, `"0.5.0"`. No `SYM(`/`SYM_P(` row is added to `symbols.c`, and `duneos_api_t` (`api.h`) is unchanged. Verified with `git diff main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/include/duneos/api.h`, which must be empty, and the `SYM` row count.
- [ ] AC3 — `tests/host/test_sd_admin.c` (added to `tests/host/Makefile` `TESTS` and built with `-Werror` against `sd_admin.c` alone) passes under `make -C tests/host test`. It covers:
  - (a) every row of the Design §3 table, including precedence when several conditions hold;
  - (b) ledger: open on `/sd` and `/sd/x` counted, `/sdx` and `/data` not; close and closedir decrement; `dup` counts; a double close does not underflow;
  - (c) an open begun before the check makes the check return `-EBUSY`, and an open begun during an operation is refused with `-EBUSY`;
  - (d) eject with 0 handles, no MTP session and no MSC returns 0.
- [ ] AC4 — `tests/host/test_fs_perm.c` `test_dev_nodes` has a `/dev/sdctl` case requiring FS_READ. `tools/dbt/tests/test_devfs_rows.py` passes. The ADR 047 table has the row.
- [ ] AC5 — `tests/host/test_mtp.c` gains cases for the session accessor (false before OpenSession, true after, false after CloseSession and after `mtp_reset`) and for OpenSession while the admin-busy probe is true, which answers `0x2019` and makes no fs op call (fake counters at 0). It passes under `make -C tests/host test`.
- [ ] AC6 — `tests/host/test_settings_model.c` passes and covers:
  - the SD panel is visible if and only if the `sdctl` capability is set;
  - actions are {Eject, Format} when mounted and {Remount} when ejected or with no card;
  - FAT type text for 12, 16 and 32, and `?` for 0;
  - the failure message for `EBUSY` with and without an open-handle count, and for `EACCES`;
  - `SM_APP_VERSION` equals the manifest `version:`.
- [ ] AC7 — `tools/dbt/tests/test_sd_admin_source.py` (reads the git index) passes. It asserts:
  - (a) the eject, remount and format paths in `vfs.c` contain no `spi_bus_free`;
  - (b) the total count of `spi_bus_free` calls in `vfs.c` is unchanged (2), each under `#if !DUNEOS_SD_BUS_SHARED`;
  - (c) `apps/user/settings/duneos.yaml` permissions include FS_WRITE (bit 64).

  `test_bspgen_sd_sibling_cs.py` and `test_bspgen_shared_spi_bus.py` still pass.
- [ ] AC8 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and for `lilygo-t-embed-cc1101`.
- [ ] AC9 — `python3 tools/dbt.py buildall` builds `settings` for both boards. `dbt build`'s symbol check reports no unresolved import. CI's `dbt system size` step passes for every profile, `t-embed-gfx` included.
- [ ] AC10 — `python3 tools/dbt.py test` passes, and so does `dbt port-inventory --check`.
- [ ] AC11 — The docs exist and are linked:
  - `docs/adr/055-sd-card-administration.md`, `docs/dev/sd-card-admin.md` and `docs/user/sd-card.md`, with both pages in `mkdocs.yml` nav;
  - `CHANGELOG.md` has an entry;
  - `CLAUDE.md` shows `56` ADRs (`000 to 055`) in both places;
  - ROADMAP §4sexies SETTINGS-05 is `[~]` with the spec link;
  - ROADMAP §6 has a SETTINGS-05 `M + T` row listing AC12-AC17.
- [ ] AC12 (board, M + T) — Info: the SD card panel shows the type, size within 1 % of the card's rated size, free space, the label (as set on a PC), and `Open files 0` once the launcher has exited. No SD card in the slot: the panel shows `no card` and offers only Remount.
- [ ] AC13 (board, M + T) — Eject, then the launcher: no SD apps are listed, the Storage panel has no `/sd` row, and `klog` has no sdmmc error. Remount: SD apps and the `/sd` row come back, with exactly one `/sd` in Storage. Do this five cycles each.
- [ ] AC14 (board, T) — After an eject, and again after a remount, the display still draws (launcher, waves) and the `subghz_replay` CC1101 probe succeeds. This is the evidence that the SPI2 bus was not freed.
- [ ] AC15 (board, M + T) — With `/sd/x` held open by a shell command (for example a `cat` reading a large file in another session, or an app holding an fd), Eject shows `Eject failed: Device or resource busy (1 files open)` and `/sd` stays mounted. With an MTP session open on a PC, Eject and Format both show the busy failure, and the PC keeps browsing.
- [ ] AC16 (board, M + T) — Format… → BACK leaves the data intact. Format… → VALIDATE on a card of at least 8 GB completes with no task-watchdog or liveness reboot. `klog` has no `alloc`/`ENOMEM`. The panel then shows FAT32, an empty label and free space close to the size. `logd` and the launcher keep running.
- [ ] AC17 (board, M + T) — This is a LEG-37 run: no stack-overflow or end-of-stack watchpoint report and no watchdog reboot across AC12-AC16. Settings opened, then each SD action, then exit: `free` is back within 512 B.

## Out of scope

- bspgen-generated files: `board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`. No new board.yaml key and no Kconfig option (see Q1).
- `DUNEOS_ABI_VERSION` and `duneos_api_t`.
- Wiring `duneos_vfs_path_busy()` into the app wrappers. USB-04 Q3 stays open.
- Formatting a card that cannot be mounted (exFAT or raw); see Q4.
- Setting a volume label; exFAT.
- Hot-plug detection.
- Re-registering USB MSC storage after a remount.
- Making `logd` and `iconcache` re-create their directories after a format.
- Rewriting `/sd/board.info` on remount.

## Risks

- **Use-after-free.** Unmounting while an uncounted fd is open: a kernel-internal `/sd` user that is not in the ledger would read through a freed FatFS `FIL`. The loader is in scope. Any other runtime kernel opener found must be added, or this must be recorded.
- **ESP-IDF unmount.** `esp_vfs_fat_sdcard_unmount` runs the sdspi host deinit. The Builder must confirm against v6.0.1 that this does not free SPI2. AC14 is the board proof.
- **Format duration.** `f_mkfs` on a large card writes megabytes of FAT over SPI from Settings' task. sdspi's busy spin does not yield (CLAUDE.md, BRICK-01), so the task watchdog or the 5 s `sd/xfer` liveness budget could fire (AC16). The format work buffer comes from the kernel heap, and the CardPuter has no PSRAM.
- **`usb.msc` builds.** The MSC storage holds the boot `s_card`. Ejecting under `usb.msc` would leave a dangling pointer, hence the blanket `-EBUSY` (Q2).
- **Sysbin size.** Settings grows, and `t-embed-gfx` sits near its 1 MiB sysbin (`dbt system size`).
- **Index-reading tests.** Tests that read tracked content read the git index, so the Builder commits before running the gates.
- **`logd` after eject.** `logd` keeps its `/sd/log` base after an eject, so its writes fail quietly until a remount, and after a format until it restarts.

## Open questions

- Q1 — Node gating: compile `drv_sdctl.c` under `DUNEOS_HAS_SD` (no Kconfig), or follow the documented driver procedure (a `CONFIG_DUNEOS_DRV_SDCTL` option plus a bspgen emit)?
  Default: `DUNEOS_HAS_SD` only. SD itself has no Kconfig switch, and this avoids touching bspgen and its tests.
  Answer: `DUNEOS_HAS_SD` only. SD itself has no Kconfig switch, and this avoids touching bspgen and its tests. (default applied automatically)
- Q2 — Under `usb.msc`, refuse eject, remount and format whenever MSC storage is registered, or only while the host owns the medium (which would mean detaching and re-attaching the MSC storage)?
  Default: refuse whenever registered (`-EBUSY`). `usb.msc` is the explicit, exclusive option (ADR 052), and runtime MSC detach has never run on a board.
  Answer: refuse whenever registered (`-EBUSY`). `usb.msc` is the explicit, exclusive option (ADR 052), and runtime MSC detach has never run on a board. (default applied automatically)
- Q3 — Label and FAT type source: FatFS (`f_getlabel` needs `FF_USE_LABEL`, which may be off in ESP-IDF's ffconf; the type comes from `FATFS.fs_type`), or a pure boot-sector parser?
  Default: `FATFS.fs_type` for the type. For the label, `f_getlabel` if enabled in v6.0.1, otherwise the boot-sector `BS_VolLab` read by a pure function tested in `test_sd_admin.c`.
  Answer: `FATFS.fs_type` for the type. For the label, `f_getlabel` if enabled in v6.0.1, otherwise the boot-sector `BS_VolLab` read by a pure function tested in `test_sd_admin.c`. (default applied automatically)
- Q4 — Should Format also work on a card that failed to mount (exFAT out of the box, or raw)?
  Default: no, not in this spec. Format needs a mounted volume. A follow-up is to be listed in ROADMAP §4sexies.
  Answer: no, not in this spec. Format needs a mounted volume. A follow-up is to be listed in ROADMAP §4sexies. (default applied automatically)
- Q5 — Errno for Remount when already mounted: `-EALREADY`, or 0 as a no-op?
  Default: `-EALREADY`. It is informative, and the panel never offers Remount in that state.
  Answer: `-EALREADY`. It is informative, and the panel never offers Remount in that state. (default applied automatically)
- Q6 — After a failed format the volume may be unusable. What state should it report?
  Default: eject internally and report `ejected`. The panel then offers Remount, and the failure line shows `strerror`.
  Answer: eject internally and report `ejected`. The panel then offers Remount, and the failure line shows `strerror`. (default applied automatically)
- Q7 — Should the panel show a second, stronger confirmation for Format (for example, typing or holding)?
  Default: one confirmation menu, the Restart pattern, titled with the size and "erases everything".
  Answer: one confirmation menu, the Restart pattern, titled with the size and "erases everything". (default applied automatically)

## Acceptance record (board-run wording)

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps a one-line summary and the link.

| SETTINGS-05 AC12-AC17 ([spec](specs/SPEC-settings-05-sd-card-panel.md), ADR 055) | M + T | AC12 the panel shows type, size within 1 % of the rated size, free, the label set on a PC and `Open files 0` once the launcher exited; no card: `no card` and only Remount. AC13 Eject then the launcher: no SD apps, no `/sd` row in Storage, no sdmmc error in `klog`; Remount brings both back with exactly one `/sd`; five cycles each. AC14 (T) after an eject and after a remount the display still draws (launcher, waves) and the `subghz_replay` CC1101 probe succeeds. AC15 an fd held on `/sd/x` (a `cat` of a large file in another session): `Eject failed: Device or resource busy (1 files open)`, `/sd` stays; with an MTP session open on a PC Eject and Format both show the busy failure and the PC keeps browsing. AC16 Format... then BACK leaves the data; Format... then VALIDATE on a card of 8 GB or more finishes with no task-watchdog or liveness reboot and no `alloc`/`ENOMEM` in `klog`, then FAT32, empty label, free close to the size; `logd` and the launcher keep running. AC17 a LEG-37 run across AC12-AC16: no stack-overflow or end-of-stack watchpoint report, no watchdog reboot; Settings opened, each SD action, exit: `free` back within 512 B. |
