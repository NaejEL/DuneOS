Status: PROPOSED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/**, kernel/duneos_kernel/include/duneos/**, apps/**, sdk/**, libdune/**, tests/host/**, tools/dbt/tests/**, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md
Depends on: SPEC-usb-04-tembed-usb-drive-safe
Priority: 1

# SPEC — SD-BUSY-01: the board stays quiet and usable while the PC owns the SD card

## Context

This was found on the T-Embed on 2026-12-14, after USB-04 (main `7b19b9b`), plugged into a PC.
- While the host owns the medium, device-side SD commands fail (`EIO`, ROADMAP USB-04).
- Something on the board keeps retrying `/sd`. The CDC shell console then shows, roughly every 2.5 s:
  - `E sdmmc_cmd: sdmmc_read_sectors: error 0x103 reading blocks 8327+[0..0]`;
  - `E diskio_sdmmc: sdmmc_read_blocks failed (0x103)`.

  These lines come in the middle of the user's typing.
- USB-04 left open its Q3: app-facing `/sd` calls should fail with `-EBUSY`. That needs `api.c`/`symbols.c` to call `duneos_vfs_path_busy()`.
- The device only gets `/sd` back when the bus is unconfigured, because an eject is not seen.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`. Never run `git restore`, `git checkout --`, `git reset` or `git rm`.

## Scope

1. **Find the retrier:** which task or app touches `/sd` periodically (launcher rescan, logd, battery_daemon, init, …). Record it in the PR.
2. **App-facing `/sd` calls return `-1`/`EBUSY` without touching the card** while the host owns the medium: `open`, `stat`, `opendir`, read and write on an open fd. Implement this through `duneos_vfs_path_busy()` in the API wrappers.
3. **No log spam.** ESP-IDF's sdmmc/diskio error lines are not emitted for refused device-side access, because the refusal happens before the driver. One `klog_i` is written when the host takes the medium, and one when it is released.
4. **The retrier backs off.** It waits for a "medium released" event or polls at most every 10 s, and it never logs per attempt.
5. **Eject gives `/sd` back.** A SCSI START STOP UNIT eject from the host (`tud_msc_start_stop_cb`, wrapped like the sector callbacks) returns the medium to the device. The FAT is not mounted twice (see `docs/dev/usb-msc-shared-spi.md`).
6. **Launcher:** while the medium is held, SD apps are hidden or marked unavailable. They come back after release without a reboot.

## Acceptance criteria

1. A host test of the `/sd` busy gate: each wrapper returns `EBUSY` while busy, does not call the driver, and works again after release.
2. A host test of the release-event and back-off logic: no more than one attempt per 10 s while busy, and an immediate retry on release.
3. A grep-level pytest: no per-attempt `klog`/`ESP_LOG` call on the retrier's `/sd` path.
4. Build-only for the CardPuter and the T-Embed passes, and `dbt test` and `make -C tests/host test` are green.

## Board run (T, human present, no SD writes from the PC)

- [ ] MANUAL — With the T-Embed plugged into a PC, the CDC shell shows no sdmmc error for 2 minutes.
- [ ] MANUAL — Ejecting the drive from the PC makes the launcher show SD apps again without a reboot.

Delivered when: merged on green CI; the board run is listed in ROADMAP §6.
