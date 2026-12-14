Status: DELIVERED
Blocking questions: none
Files scope: boards/lilygo-t-embed-cc1101/**, profiles/t-embed-*/**, kernel/duneos_kernel/src/drivers/usb/**, kernel/duneos_kernel/src/drivers/drv_spi.c, kernel/duneos_kernel/src/drivers/display/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, arch/xtensa_esp32s3/hal/hal_spi.c, tools/duneos-bspgen.py, tools/dbt/**, tests/host/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, README.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: SPEC-brick-01-no-unrecoverable-board
Priority: 2

# SPEC — USB-04: the T-Embed shows its SD card as a USB drive, safely

## Context

USB-03 (`specs/SPEC-usb-03-tembed-usb-drive.md`, PR #150, diff in `git show 88460f0`) did three things, then PR #151 (`d29abb4`) reverted it:
- it switched `boards/lilygo-t-embed-cc1101/board.yaml` to `console: none` and `usb: { mode: otg, vid: 0x303A, pid: 0x4DAE, msc: { backend: sd }, cdc: { enabled: true } }`, as on the CardPuter;
- it moved the four `profiles/t-embed-*` to `usb_shell`;
- it changed the T-Embed flash-page note (`tools/dbt/release_pages.py:40`).

On 2026-12-14 the board froze during a bulk MSC write (see BRICK-01), which is why it was reverted. The T-Embed is back on USB-Serial-JTAG.

**Known from the code:**
- On the T-Embed, SPI2 carries the SD card (CS 13), the ST7789 (CS 41) and the CC1101 (CS 12). `DUNEOS_SD_BUS_SHARED` is set. SD-01 holds the sibling CS lines high before the mount (`vfs.c:255-264`). The CardPuter's SD is alone on its bus.
- The SD is mounted through `esp_vfs_fat_sdspi_mount` (`vfs.c:295`). `drv_usb_register()` hands the same `sdmmc_card_t` to `tinyusb_msc_new_storage_sdmmc` with `TINYUSB_MSC_STORAGE_MOUNT_USB` (`drv_usb.c:274-301`).
  - The comment at `drv_usb.c:286-289` says `vfs.c` keeps `/sd`.
  - The mount-change callback logs when `/sd` is unmounted or remounted (`drv_usb.c:155-164`).
- Other SPI2 users and how they wait:
  - the display uses `spi_device_transmit` under the `drv_fb_st7789` mutex (`st7789_hw.c:168,176`, `drv_fb_st7789.c:144-185`);
  - raw `/dev/spi-1` (CC1101 apps) uses a per-slot mutex with `portMAX_DELAY` (`drv_spi.c:92`).

  No DuneOS driver holds the bus exclusively across transactions. Arbitration is left to ESP-IDF's per-transaction bus lock.
- The CDC log path does not block (`drv_usb_cdc.c:164-176`: 10 ms mutex wait, flush timeout 0).

**Not established:** the suspected cause is MSC sector I/O, run from the TinyUSB task, racing another SPI2 user or blocking without bound. The following must be read in the esp_tinyusb version pinned in `dependencies.lock`:
- which task runs the MSC sector callbacks;
- what timeout their sdspi calls use;
- whether sdspi takes the bus with an unbounded wait;
- whether device-side FatFS and host writes touch the card at the same time.

## Pre-read facts (orchestrator investigation, 2026-12-14 — do NOT read outside the worktree)

The builder's allow list forbids reading `~/.espressif` and listing `managed_components/` with shell commands. The facts below were read from the pinned sources: esp_tinyusb 2.2.0 and tinyusb 0.19.0~3 (`dependencies.lock`), and ESP-IDF v6.0.1. Cite them as given and use the Read tool on files inside the worktree only.

**Task and the write path**
- The MSC callbacks run in the "TinyUSB" task: esp_tinyusb `tinyusb_task.c:145-151`, priority 5, stack 4096, core 1 (`tinyusb_default_config.h:72-85`).
- Reads are synchronous (`tinyusb_msc.c:241-258`).
- Writes are deferred, but stay in the same task:
  - `tud_msc_write10_cb` (`tinyusb_msc.c:1267`) copies the data into one per-storage buffer;
  - `usbd_defer_func` (`:380`) posts to TinyUSB's event queue with `OSAL_TIMEOUT_WAIT_FOREVER` (`tinyusb/src/osal/osal_freertos.h:255`, queue depth 16);
  - `tusb_write_func` (`:305`) runs later and only logs errors (`:324-326`). The host has already received its ACK by then.

**Every wait on the sector path, top down**
1. esp_tinyusb `mux_lock`: `portMAX_DELAY` (`tinyusb_msc.c:255,290`). Unbounded.
2. `sdmmc_read_sectors` / `sdmmc_write_sectors` (`storage_sdmmc.c:63,70`). The command timeout is `host.command_timeout_ms` if non-zero; otherwise 1000 ms for commands and 5000 ms for writes (`sdmmc_common.h:46-47`).
3. sdspi `_lock_acquire(&s_lock)`, a static lock shared by every slot (`sdspi_transaction.c:18,98`). Unbounded.
4. `spi_device_acquire_bus(portMAX_DELAY)` (`sdspi_host.c:500`). Unbounded, and finite timeouts are rejected (`spi_master.c:1317`). **The bus stays held for the whole command, busy-waits included, until `sdspi_host.c:539`.**
5. `poll_busy`:
   - It uses polling transmit (`sdspi_host.c:69-70`) and spins on `esp_timer` with no yield (`:626-644`).
   - After each written block it waits up to `cmd->timeout_ms` = 5000 ms (`:988`), and again after STOP_TRAN (`:1011`). The pre-command wait is 40 ms (`:333`).
   - **This is a CPU spin of up to 5 s at priority 5 on core 1. With BRICK-01, the task watchdog (5 s, panic) watches IDLE1, so this spin can now reboot the board on a slow card. It also starves the display and the CC1101 for that whole time.**
6. `poll_data_token` (reads): up to 1000 ms, spinning (`:652-688`).
7. `spi_device_polling_transmit` polling_end busy-loops on the tick count with `portMAX` (`spi_master.c:1434-1438,1470`). It is unbounded if the hardware never completes.
8. Data phases go through `spi_device_transmit` (`sdspi_host.c:829,951`). Both queue and get-result use `portMAX_DELAY` (`spi_master.c:1300,1305`).

**SPI bus arbitration**
- Arbitration happens per sdspi command, not per transaction (`spi_bus_lock.c:37-129`, `spi_master.c:1043-1050`).
- While sdspi holds `acquire_bus`, `spi_device_transmit` on the ST7789 or the CC1101 blocks for the whole command. A holder that never releases starves the other devices forever.

**Mount behaviour**
- With `TINYUSB_MSC_STORAGE_MOUNT_USB` and `auto_mount_off=1` (`drv_usb.c:210`), esp_tinyusb never mounts or unmounts `/sd` (`tinyusb_msc.c:953-959,755,771`).
- `tud_test_unit_ready` always reports ready (`:1203`), so device FatFS and the host could both write.
- Switching to APP through `tinyusb_msc_set_storage_mount_point` would call `esp_vfs_fat_register("/sd")` (`:488-495`) and collide with `vfs.c`'s mount. This is inferred, not tested.

**Hook points**
- The storage functions are `static inline` (`tinyusb_msc.c:241,276,305,346`; `storage_sdmmc.c:59,66,88`) and the `tud_msc_*_cb` are strong, so none of them can be overridden.
- The usable hooks are:
  - linker `--wrap` on `tud_msc_read10_cb` / `tud_msc_write10_cb`, which the worktree already does;
  - `--wrap` on `sdmmc_read_sectors` / `sdmmc_write_sectors`, which also covers FatFS;
  - `host.do_transaction`, which `vfs.c` already uses.

**Consequences the implementation must handle** (added to the scope)
- A `poll_busy` spin must not trip the task watchdog. Make `host.command_timeout_ms` (or the sdspi busy wait) yield, or keep it strictly below `CONFIG_ESP_TASK_WDT_TIMEOUT_S`. A slow but healthy card must never reboot the board; this is BRICK-01's "no progress, not duration" rule. Document the choice.
- A deferred write failure is reported to the host on the next command, as a sense key, rather than only logged — or say why that is impossible.
- No duplicate FAT mount on `/sd` (see Mount behaviour).

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

1. **Investigation, recorded in `docs/dev`.** Add a short section "USB MSC on a shared SPI bus". It cites file:line in DuneOS and in the pinned esp_tinyusb / ESP-IDF sources, and states:
   - (a) the task and priority that run the MSC read/write callbacks;
   - (b) every wait on the MSC sector path, and whether it is bounded;
   - (c) how each SPI2 user is serialised against SD sector I/O;
   - (d) whether device-side `/sd` access is possible while the host has the medium;
   - (e) what stays unconfirmed until the board run.
2. **MSC access is bounded and serialised.**
   - Every SD sector read or write made for MSC is serialised with every other SPI2 user, through a DuneOS lock or ESP-IDF's bus lock as documented in 1(c).
   - The wait for the bus has a named bound (Q2).
   - On a timeout or an SD error, the MSC callback reports failure, and the host receives a SCSI CHECK CONDITION with a sense key (Q4) instead of no answer.
   - No wait on the MSC path is unbounded.
   - The CardPuter shares this code and keeps working.
3. **A pure, host-testable helper**, header under `kernel/duneos_kernel/include/duneos/` and source in `drivers/usb/`.
   - It takes the lock and I/O operations as parameters and applies the bound.
   - It maps the outcome to the callback's return value and to a sense triple.
   - The MSC callbacks go through it.
4. **Device-side `/sd` while the host has the medium:** apply Q3.
5. **The OTG change, on the base T-Embed (owner decision 2026-12-14: the SD as a USB drive is the default).**
   - Re-apply USB-03 to `boards/lilygo-t-embed-cc1101/board.yaml`: `console: none` and `usb: { mode: otg, vid: 0x303A, pid: 0x4DAE, msc: { backend: sd }, cdc: { enabled: true } }`. Update the comments that name the console or shell.
   - Every `profiles/t-embed-*` starts `/bin/usb_shell.dap` with `restart: always` and stages `reboot`, so it passes BRICK-01's rule.
   - Update the T-Embed flash-page note (`tools/dbt/release_pages.py`): enter download mode with `reboot download` from the DuneOS shell, or hold the knob (BOOT) while the board resets.
   - Wrap the MSC sector path in BRICK-01's liveness sections, so a blocked MSC access reboots the board instead of freezing it.
   - No sibling board directory and no variant profile. An earlier pass of this cycle created `boards/lilygo-t-embed-cc1101-usbdrive/` and `profiles/t-embed-usbdrive/` from an outdated spec: the orchestrator deletes them; do not touch them. Fold any useful content into the base T-Embed and its profiles. Never run `git restore`, `git checkout --`, `git reset` or `git rm` (the guard blocks them and stops the cycle): to undo an earlier edit, edit the file back with Edit.
6. **Docs.**
   - `docs/user/flashing.md` and the T-Embed user pages say the SD shows up as a USB drive and how to enter download mode (`reboot download`, or the knob held at reset). Grep the docs and `CLAUDE.md` for `usb_jtag` and `jtag_shell` on the T-Embed, and fix every hit.
   - `ROADMAP.md` gets an entry under "Milestone — Finished Xtensa product" and a §6 row.
   - Add a `CHANGELOG.md` `[Unreleased]` entry.

## Acceptance criteria

1. A pytest regenerates the T-Embed board into `tmp_path` (no gitignored read). Its `sdkconfig.board` has the same TinyUSB/MSC/CDC lines as the CardPuter's, plus `CONFIG_ESP_CONSOLE_NONE=y`.
2. `safe_init_app("lilygo-t-embed-cc1101")` returns `usb_shell`.
3. Every `profiles/t-embed-*` passes `test_system_check_passes_for_every_profile`, including BRICK-01's rule.
4. The T-Embed flash-page data carries the `reboot download` / knob instruction.
5. Host test `tests/host/test_msc_guard.c` is added to the Makefile, the LEG-17 count and the CI floor. It covers four cases:
   - the lock is available: the operation runs exactly once, and success maps to success;
   - the lock is not available within the bound: the operation is never called, and the result is a timeout with the sense from Q4;
   - the operation returns an I/O error: failure, with the medium-error sense and no retry;
   - the bound is a named constant or a Kconfig value, not a literal at the call site.
6. The MSC sources under `kernel/duneos_kernel/src/drivers/usb/` contain no `portMAX_DELAY` or `OSAL_WAIT_FOREVER` on the sector path. `drv_usb_cdc.c`'s app-side `cdc_write` is exempt. The PR names the file:line where each MSC callback calls the helper.
7. The `docs/dev` section from Scope 1 exists and covers points (a) to (e).
8. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the T-Embed and the CardPuter. `buildall`, `python3 tools/dbt.py test` and `make -C tests/host test` are green.
9. The MSC sector callbacks run inside BRICK-01 liveness sections; the PR names the file:line. The ROADMAP §6 row and the CHANGELOG entry exist.

## Board run (post-merge, human-supervised — the factory runs nothing on the T-Embed)

- [ ] MANUAL (T, `t-embed-release`). With the launcher on screen:
  1. the PC copies a file of at least 20 MB to the drive and reads it back with an identical checksum;
  2. `reboot download` from the CDC shell, then `dbt flash kernel` + `dbt system flash`, reflash the board.

  No button press and no disassembly at any step, and `klog` shows no watchdog reboot.
- [ ] MANUAL (M). A 20 MB MSC copy and its read-back still work, as a regression check of the shared code.

## Out of scope

- The ABI. If an exported symbol changes, bump `DUNEOS_ABI_VERSION`.
- bspgen-generated files.

## Risks

- The root cause is unconfirmed; only the board run proves the fix. A freeze inside a wrapped section now reboots the board (BRICK-01 Scope 4b), so it never requires opening.
- This is shared code, so the CardPuter's MSC changes too. LEG-37 applies: check both boards for stack-watchdog reports.
- A bound that is too short could fail healthy but slow SD writes (Q2).

## Open questions

- Q1 — Ship OTG as the T-Embed default or behind a variant.
  Answer: the default (owner, 2026-12-14), made safe by BRICK-01.
- Q2 — The bound on the MSC wait for the bus.
  Default: 1 s to acquire the bus. SD command timeouts stay sdspi's own, documented in Scope 1(b).
  Answer: 1 s to acquire the bus. SD command timeouts stay sdspi's own, documented in Scope 1(b). (default applied automatically)
- Q3 — Device-side `/sd` while the host has the medium.
  Default: record the current state in Scope 1(d). If device FatFS and host sector writes are both live, make device-side `/sd` I/O fail with `-EBUSY` while the medium is exposed.
  Answer: record the current state in Scope 1(d). If device FatFS and host sector writes are both live, make device-side `/sd` I/O fail with `-EBUSY` while the medium is exposed. (default applied automatically)
- Q4 — Sense codes.
  Default: NOT READY (0x02, ASC 0x04) on a timeout, MEDIUM ERROR (0x03) on an SD I/O error.
  Answer: NOT READY (0x02, ASC 0x04) on a timeout, MEDIUM ERROR (0x03) on an SD I/O error. (default applied automatically)
- Q6 — Should the display yield SPI2 to MSC?
  Default: no. ESP-IDF's per-transaction arbitration plus the bound are enough.
  Answer: no. ESP-IDF's per-transaction arbitration plus the bound are enough. (default applied automatically)

Delivered when: merged on green CI; the T-Embed board run and the CardPuter regression row are listed in ROADMAP §6.
