Status: PROPOSED
Blocking questions: none
Files scope: boards/lilygo-t-embed-cc1101/**, boards/lilygo-t-embed-cc1101-usbdrive/**, profiles/t-embed-*/**, kernel/duneos_kernel/src/drivers/usb/**, kernel/duneos_kernel/src/drivers/drv_spi.c, kernel/duneos_kernel/src/drivers/display/**, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/include/duneos/**, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/Kconfig, arch/xtensa_esp32s3/hal/hal_spi.c, tools/duneos-bspgen.py, tools/dbt/**, tests/host/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, README.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: specs/SPEC-brick-01-no-unrecoverable-board.md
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
5. **The OTG change, re-applied behind a gate (Q1).**
   - Add `boards/lilygo-t-embed-cc1101-usbdrive/board.yaml`. It equals the T-Embed's `board.yaml` except for `board.name`, `console: none`, the USB-03 `usb:` block and the comments that name the console or shell.
   - Add `profiles/t-embed-usbdrive/profile.yaml`, based on `t-embed-gfx`. It starts `/bin/usb_shell.dap` with `restart: always`, stages `reboot`, and passes BRICK-01's rule.
   - `boards/lilygo-t-embed-cc1101/**`, the four existing `t-embed-*` profiles and `release_pages.py` stay on JTAG.
6. **Docs.**
   - `docs/user/flashing.md` gets a short "T-Embed USB drive (preview)" paragraph covering how to flash the variant, how to enter download mode (`reboot download`, or the knob held at reset), and a warning that the board run is pending.
   - `ROADMAP.md` gets an entry under "Milestone — Finished Xtensa product" and a §6 row.
   - Add a `CHANGELOG.md` `[Unreleased]` entry.

## Acceptance criteria

1. `tools/dbt/tests/test_tembed_usbdrive_variant.py`:
   - loading both `board.yaml` files gives dicts equal except for `board.name`, `board.console` and `board.usb`;
   - the variant's `usb` equals the CardPuter's `vid`/`pid`/`mode`/`msc`/`cdc`.
2. In the same test, with bspgen regenerated into `tmp_path` (no gitignored read):
   - the variant's `sdkconfig.board` has the same TinyUSB/MSC/CDC lines as the CardPuter's, plus `CONFIG_ESP_CONSOLE_NONE=y`;
   - the base T-Embed's keeps its USB-Serial-JTAG console and has no TinyUSB lines.
3. `safe_init_app()` returns `usb_shell` for the variant and `jtag_shell` for the base T-Embed.
4. `t-embed-usbdrive` passes `test_system_check_passes_for_every_profile`, including BRICK-01's rule. `tools/dbt/tests/test_ci_matrix.py` lists it, and CI builds the variant kernel.
5. Host test `tests/host/test_msc_guard.c` is added to the Makefile, the LEG-17 count and the CI floor. It covers four cases:
   - the lock is available: the operation runs exactly once, and success maps to success;
   - the lock is not available within the bound: the operation is never called, and the result is a timeout with the sense from Q4;
   - the operation returns an I/O error: failure, with the medium-error sense and no retry;
   - the bound is a named constant or a Kconfig value, not a literal at the call site.
6. The MSC sources under `kernel/duneos_kernel/src/drivers/usb/` contain no `portMAX_DELAY` or `OSAL_WAIT_FOREVER` on the sector path. `drv_usb_cdc.c`'s app-side `cdc_write` is exempt. The PR names the file:line where each MSC callback calls the helper.
7. The `docs/dev` section from Scope 1 exists and covers points (a) to (e).
8. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the variant, the base T-Embed and the CardPuter. `buildall`, `python3 tools/dbt.py test` and `make -C tests/host test` are green.
9. `git diff` against `main` shows no change to `release_pages.py`'s T-Embed entry or to the four existing `profiles/t-embed-*`. The ROADMAP §6 row and the CHANGELOG entry exist.

## Board run (post-merge, human-supervised — the factory runs nothing on the T-Embed)

- [ ] MANUAL (T, variant + `t-embed-usbdrive`, flashed over JTAG). With the launcher on screen:
  1. the PC copies a file of at least 20 MB to the drive and reads it back with an identical checksum;
  2. `reboot download` from the CDC shell, then `dbt flash kernel` + `dbt system flash`, reflash the board.

  No button press and no disassembly at any step, and `klog` shows no watchdog reboot.
- [ ] MANUAL (M). A 20 MB MSC copy and its read-back still work, as a regression check of the shared code.

## Out of scope

- Folding the variant into the base T-Embed. That is a follow-up once the board run passes.
- Listing the variant in `dbt release` or on the web flasher.
- The ABI. If an exported symbol changes, bump `DUNEOS_ABI_VERSION`.
- bspgen-generated files.

## Risks

- The root cause is unconfirmed; only the board run proves the fix. If the board freezes again in a blocked state, BRICK-01 does not reboot it.
- This is shared code, so the CardPuter's MSC changes too. LEG-37 applies: check both boards for stack-watchdog reports.
- Two hand-edited YAMLs can drift apart. AC1 guards against it.
- A bound that is too short could fail healthy but slow SD writes (Q2).

## Open questions

- Q1 — How to ship OTG while the T-Embed default stays on JTAG.
  Default: (a) a sibling board directory plus profile, with a drift test.
- Q2 — The bound on the MSC wait for the bus.
  Default: 1 s to acquire the bus. SD command timeouts stay sdspi's own, documented in Scope 1(b).
- Q3 — Device-side `/sd` while the host has the medium.
  Default: record the current state in Scope 1(d). If device FatFS and host sector writes are both live, make device-side `/sd` I/O fail with `-EBUSY` while the medium is exposed.
- Q4 — Sense codes.
  Default: NOT READY (0x02, ASC 0x04) on a timeout, MEDIUM ERROR (0x03) on an SD I/O error.
- Q5 — Which profile the variant is based on.
  Default: `t-embed-gfx`, plus `usb_shell` started and `reboot` staged.
- Q6 — Should the display yield SPI2 to MSC?
  Default: no. ESP-IDF's per-transaction arbitration plus the bound are enough.

Delivered when: merged on green CI with the T-Embed default still on JTAG; the T-Embed board run and the CardPuter regression row are listed in ROADMAP §6.
