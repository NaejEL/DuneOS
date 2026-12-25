# Roadmap — the Finished Xtensa product milestone

The milestone block of the former single-file `ROADMAP.md`, moved with its text unchanged. It gates every non-Xtensa port and the first public release. The front page [`ROADMAP.md`](../../ROADMAP.md) lists what is open; the hardware checks are in [`board-runs-pending.md`](board-runs-pending.md).

### Milestone — Finished Xtensa product 🟣 GATES PHASE 28 AND THE PUBLIC RELEASE

**Owner decision, 2026-12-12/13.** No non-Xtensa port (Phase 28 onward), no first public release
and no launch posts (Reddit, Discord, later Hacker News) until this milestone is closed. Reason:
know what the HAL really is, and what a port must rewrite, before attacking another architecture.
**Owner decision, 2026-12-17: the milestone also holds everything that fixes an abstraction the
port would otherwise rewrite.** A port is only worth doing on finished abstractions; otherwise
every remaining decoupling is done twice, once for Xtensa and once for the new architecture. So
before any new architecture the milestone includes the POSIX section (POSIX-02..07), the end of
Phase 26 (OSAL-03 PicoLibc, OSAL-04 WiFi blob, code landed), Phase 27 completely (N3, N4, the native
`duneos_vfs` replacing `esp_vfs`, and the lwIP vendoring decision, taken before the port: done 2026-12-17), and
Phase 28.5 (ESP-IDF decoupling of the entry point: it fixes the core/SDK boundary the port must
respect).

1. **Finish Phases 20, 26 and 27.**
   - [x] TLSF-02 — a pool for captured runs (`specs/SPEC-tlsf-02-captured-pool.md`): board run 2026-12-14.
   - [ ] TLSF-01 board runs AC12 (Phase 20): launcher handoff path and the CardPuter radar re-run still open (AC11 CardPuter and AC12 from-shell runs on both boards done 2026-12-17).
   - [x] OSAL-02 — `freertos/*.h` and `esp_heap_caps.h` out of the last core files
     (`specs/SPEC-osal-02-core-purge.md`): board run 1, 2026-12-14.
   - [x] OSAL-03 (PicoLibc vendored for apps, [ADR 063](../../docs/adr/063-app-libc-vendored-picolibc.md)):
     board run passed on both boards 2026-12-18 (`test_posix_libc` 32 checks, 0 failed).
   - [x] OSAL-04 (WiFi driver reaches the blob only through the WiFi HAL, #219): board run passed on both boards 2026-12-17.
   - [x] N4 (`poll()` + `vfs.h` → `int`/-errno, ABI 8; #204): board run passed 2026-12-17 on both boards (poll windows, five kills while blocked in `poll()` stop at a safe point in 1-3 ms, no alert).
   - [x] N3 (kernel owns the WiFi `struct netif`, #202): board run passed 2026-12-17 on both boards (association, DHCP, ping to the internet, reconnect after a drop, 0 alerts).
   - [~] The rest of Phase 27: the native `duneos_vfs` stages S0-S2 and S4 are merged; S3 (sockets) is delivered on host and build gates, its board run is pending ([Pending board runs](board-runs-pending.md)); S5 (purge) is delivered on host and build gates, board run pending ([Pending board runs](board-runs-pending.md)); `hal_net.h`, BSD sockets remain.
   - [x] **lwIP decision (owner, 2026-12-17)**: ESP-IDF's lwIP behind a narrow seam on ESP-IDF targets, upstream lwIP vendored at the first non-ESP-IDF target (ADR 013 addendum, `specs/SPEC-net-lwip-01-stack-decision.md` option A). [detail](../roadmap-archive.md#r-035)
   - [~] **PWR-01 — screen off on inactivity**: backlight off + ST7789 `SLPIN`, wake on any input.
     DELIVERED (host/pytest gates); board run 2026-12-14: the idle knob works, darkness and wake need a human; board run open ([spec](../../specs/SPEC-pwr-01-screen-off-idle.md),
     [ADR 051](../../docs/adr/051-screen-idle-policy.md)); two-board run (CardPuter, T-Embed, 60 s) pending.
   - [~] **INPUT-ISR-01 — event-driven input, sleep-ready while the screen is off** ([spec](../../specs/SPEC-input-isr-01.md),
     [ADR 069](../../docs/adr/069-event-driven-input-and-light-sleep.md)). DELIVERED (host and build gates; board run open, §6): buttons are
     kernel-side on interrupts (`btn_gpio` retired), every source has a sleep-ready state while the screen is off (no PM lock, wake lines
     armed, PCNT parked), a held key lights the screen, and the CardPuter matrix scan costs 16 gpiochip ioctls, not 80. No ABI bump.
   - [ ] **PWR-02 — automatic light sleep** (`CONFIG_PM_ENABLE` + tickless idle). Blocked by
     USB-Serial-JTAG/CDC dropping in light sleep; INPUT-ISR-01 lifts the polled-input blocker
     (the CardPuter matrix keeps its scan and cannot wake on a key).
   - [~] **PWR-03 — "sleep" menu entry / button** ([spec](../../specs/SPEC-pwr-03-sleep-and-wake-locks.md), [ADR 067](../../docs/adr/067-wake-locks-and-deep-sleep.md)) = deep sleep, wake on an RTC GPIO; wake is a
     reboot. `power sleep`, Settings "Sleep", G0 on the CardPuter and the side key on the T-Embed. Delivered on the host and build gates; board runs AC15 and AC21-AC24 open ([Pending board runs](board-runs-pending.md)).
   - [~] **Wake locks** (`PM_LOCK_CPU`, `PM_LOCK_DISPLAY`, `/dev/power`, bit `POWER`), moved from Phase 31. Same delivery and board runs.
3. **Settings and look.**
   - [ ] SETTINGS-03..07 (§4sexies).
   - [~] **System-wide theme**: DELIVERED by SETTINGS-02 (code and host gates; board runs in [Pending board runs](board-runs-pending.md)).
     The choice is the persisted `theme` pref (ADR 054): `ui_create()` and `ui_icon_theme()`
     resolve it once per process, Settings saves it, the launcher, `iconcache` and `drview`
     follow. Palettes: the owner's landing-site palettes (5 palettes × dark/light) plus `dune`
     (brand navy/orange/sand), the default — owner decision 2026-12-15; the eleven palettes
     shipped with ICONS-02. Left: apps already running keep their theme until restarted (no
     live broadcast).
   - [~] SETTINGS-08 — wallpaper: DELIVERED (code and host gates; board runs in [Pending board runs](board-runs-pending.md)).
   - [~] **ICONS-04 — a distinct glyph for every app**
     ([spec](../../specs/SPEC-icons-04-app-glyphs.md)): ICONS-02 copied the category glyphs into each
     app's `icon.svg`; each app now has its own MDI glyph, and `test_app_icon_glyphs.py` refuses an
     app icon equal to a category or to another app. Code delivered; board run pending ([Pending board runs](board-runs-pending.md)).
   - [~] **ICONS-03 — prototype of the on-device SVG icon renderer, judged on host**
     ([spec](../../specs/SPEC-icons-03-svg-render-prototype.md)): nanosvg's rasterizer (11 KB measured on
     xtensa `-Os`; full nanosvg is 33 KB plus unexported libm and soft double, rejected) + a path-only
     parser, single precision. Host PNGs of style B (dark tile, category-colour border and Material
     glyph) at the carousel's exact sizes, 2 themes, both panels. Owner decision 2026-12-14.
   - [~] **ICONS-02 — SVG icons rendered once per size and theme, cached on the SD**
     ([spec](../../specs/SPEC-icons-02-svg-icon-cache.md)): `icon_svg` in the manifest (path subset,
     ≤ 2 KB, ≤ 8 shapes, theme-role fills); dbt prerenders `/sd/share/icons/<theme>/<size>/`; a
     one-shot `iconcache` bin renders what is missing on the device; the carousel blits 1:1, the
     launcher never contains the renderer; generic `application` icon as the only fallback.
     Owner validated style and sizes 2026-12-15; eleven themes, `dune` by default. Code
     delivered (renderer `tools/iconproto` shared with dbt's `iconrender` and the `iconcache`
     bin, ABI unchanged); **board visual check on M and T pending ([Pending board runs](board-runs-pending.md))**. Follow-up
     (RELEASE-04): the SD tree built by `dbt release` and `dbt system deploy` holds the
     icon cache of the `apps_flash` and `apps_sd` apps; the `data:` trees (e.g.
     `i2cscope/*.scn`) are not in the release zip yet.
   - [~] **LAUNCHER-03 — the launcher is a neutral core and swappable fronts** ([spec](../../specs/SPEC-launcher-03-core-and-fronts.md), [ADR 068](../../docs/adr/068-launcher-core-and-fronts.md)). `apps/user/launcher_core/` (catalogue, selection, verdict, launch, iconcache trigger, by app index) is compiled into the carousel front `launcher`, as `shell_core` is into the shells; the grid front is a separate spec. The launcher takes no more RAM than before on either board. **Board run pending ([Pending board runs](board-runs-pending.md)).**
   - [x] **LAUNCHER-SPEED-01** ([spec](../../specs/SPEC-launcher-speed-01.md)): glyph runs in `gfx_text` and a field-only status bar repaint; delivered, both boards run.
   - [x] **SD-FAST-01**: the kernel skips the status command ESP-IDF sends after a good SD read (0.5 ms of about 2.5 ms per single-sector read); delivered, both boards run.
   - [x] **SMALL-FIXES-01** ([spec](../../specs/SPEC-small-fixes-01.md)): `true`/`false` builtins, a `PSRAM` row in `free` (`duneos_meminfo_t` +3 fields, ABI 11), `iconcache` heap for 128 px on PSRAM boards, `DUNEOS_SD_FREQ_KHZ` applied (20 MHz kept everywhere); run 2026-12-19 on CardPuter, T-Embed and Guition (3 boots each, no panic or watchdog; Guition `iconcache` rendered 15 icons at 128 px, pool 131072 B in PSRAM, no ENOMEM). Open: a faster SD clock, if any board ever declares one.
   - [x] **ICONS-PACK-01** ([spec](../../specs/SPEC-icons-pack-01.md)): one `icons.pack` per theme written by dbt and read first by the launcher, with an offset cache; on the CardPuter a move takes 255 to 159 ms (categories) and 194 to 122 ms (apps); delivered.
   - [x] **SDK-SLIM-01 — smaller SDK code in every app** ([spec](../../specs/SPEC-sdk-slim-01.md), ADR 022 addendum). [detail](../roadmap-archive.md#r-036)
   - [~] **SDK-SLIM-02 — font stored once, palettes out of the apps** ([spec](../../specs/SPEC-sdk-slim-02.md), ADR 022 and 054 addenda). `cardputer-full` exec + data 481296 -> 470396 B, `t-embed-full` 540996 -> 529324 B; F-B measured -8 B and rejected. **Board run pending ([Pending board runs](board-runs-pending.md)).**
   - [x] **RAM-GC-01 — every Xtensa `.dap` is garbage-collected from `app_main`** ([spec](../../specs/SPEC-ram-gc-01-dap-section-gc.md), ADR 022 addendum). Per-function sections, `ld -r --gc-sections` and a merge script (`tools/dbt/toolchain/app_gc_xtensa.ld`): the CardPuter boot set 77088 -> 65704 B resident (-14.8%), the launcher 34128 -> 27524 B, the T-Embed boot set 78784 -> 66048 B; the CardPuter S2a background no longer short (exec pool 69976 -> 58624 B). RISC-V keeps its link; LTO rejected. Loader and ABI unchanged. **Board run pending ([Pending board runs](board-runs-pending.md)).**
   - [~] **MEM-01 — the launcher starts, and iconcache renders, on both boards**
     ([spec](../../specs/SPEC-mem-01-launch-memory.md), ADR 008 and 023 addenda). D1-D7 delivered. **Board checks B0-B9 pending ([Pending board runs](board-runs-pending.md)).** HEAP-PSRAM-01: heap pools >8 KiB use PSRAM (T-Embed run passed 2026-12-18). **RAM-02**: heap code in flash (passed). **RAM-03** ([spec](../../specs/SPEC-ram-03-internal-ram-levers.md)): klog ring in RTC SLOW (7680 B), `main_task` freed, supervisor stack measured, MTP payload per SendObject, wifi_daemon survey on demand. Board run 2026-12-16 (CardPuter `cardputer-full`): idle free 119080 B (RAM-02 alone 90880), WiFi up free 60684 B, 2-min stress low-water 45224 B (target > 30000 met, AC-B1); supervisor stack default 24576 -> 7168 B (peak 3676 B); `ram_budget.yaml` re-measured. Left: re-run after the resize (AC-B7), cold-boot half of AC-B2, forced-exhaustion half of AC-B3, launcher to settings keyboard path.
4. **Close the open board validations.**
   - [ ] 24.7 — recovery pin (SAFE-01 criterion 13; AC16 passed 2026-12-14, AC13 needs a human holding the side key).
   - [ ] 24.14 — input intents, criteria 18/19 of `specs/SPEC-input-portability.md`.
   - [x] 24.9.5 — `run test_crash` returns to the prompt without restarting the shell (2026-12-14).
   - [ ] AUDIO-01 — board runs AC17-AC20 (`specs/SPEC-audio-01-i2s-audio.md`); AC19 partial 2026-12-14, the audible tone needs a human.
   - [~] **BRICK-01 — no board ends up unrecoverable without opening it**
     ([spec](../../specs/SPEC-brick-01-no-unrecoverable-board.md)): task-watchdog panic, explicit
     interrupt watchdog and print-and-reboot (project-wide), the reset reason logged at boot, and a
     `dbt system check/build/flash` rule that a TinyUSB profile keeps `reboot download` reachable.
     Kernel liveness sections (`liveness.c`, `liveness_guard.c`) reboot the board when one elementary
     hardware operation makes no progress for its own budget (one SD command through the host's
     `do_transaction`, which also covers FatFS, app I/O and the USB MSC sectors; one CDC TX flush;
     5 s each): a task **blocked** forever is invisible to the idle-only task watchdog.
     `CONFIG_DUNEOS_LIVENESS_TEST_HOOK` (default n) ships the board-run blocking hook.
     DELIVERED (host gates), board run open ([Pending board runs](board-runs-pending.md)).
   - [~] **RESET-01 — recover a hung TinyUSB board from the PC**
     ([spec](../../specs/SPEC-reset-01-usb-touch-recovery.md)): a DTR drop at exactly 1200 baud on the CDC
     port reboots into ROM download mode, at 2400 baud into a plain reboot, decided by the pure
     `usb_touch.c` in the TinyUSB task (no lock, ROM software reset), so a blocked `usb_shell` no
     longer needs a battery pull. `dbt reboot [--download]`, and `dbt flash kernel` / `system flash`
     on a running CDC board: shell command first, the touch after 3 s. `apps/user/test_block`
     blocks the shell. ABI unchanged. DELIVERED (host gates), board run open ([Pending board runs](board-runs-pending.md)).
   - [~] **SD-BUSY-01 — the PC and the board share the SD card through MTP**
     ([spec](../../specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)): MSC hands the PC raw sectors, so
     the board must stop using `/sd` meanwhile (seen 2026-12-14: `sdmmc_read_blocks failed (0x103)`
     every ~2.5 s). Owner decision 2026-12-14: the board must keep using its SD; MTP makes the
     board the only FAT owner, the PC goes through it ([ADR 052](../../docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)).
     `usb.mtp` is the default on both boards; `usb.msc` stays an explicit, exclusive option.
     The responder (`mtp.c`: handle table, datasets, VFS mapping) is host-tested
     (`tests/host/test_mtp.c`); the TinyUSB transport (`drv_usb_mtp.c`, a class driver) compiles and
     links for the T-Embed but has **never run on a board**, and the CardPuter is not yet built:
     [`docs/dev/usb-mtp.md`](../../docs/dev/usb-mtp.md) "Limits and untested areas" lists what the first board run
     has to confirm (RAM cost included). Board run open ([Pending board runs](board-runs-pending.md)).
   - [~] **GFX-AUTO-01 — libgfx chooses its drawing model from the board, banded draw**
     ([spec](../../specs/SPEC-gfx-auto-01-banded-draw.md), [ADR 058](../../docs/adr/058-gfx-drawing-models.md)):
     `GFX_MODE_AUTO` (kernel framebuffer on fb0, else BANDED), `GFX_MODE_BANDED`, `gfx_frame`,
     `gfx_frame_region`, `gfx_set_band_height`, `gfx_effective_mode`; settings, radar and snake
     migrated, launcher and the rest stay STREAM. Host test `test_gfx_band`. Run 2026-12-16 passed (spec "Board run results"); owner visual check passed 2026-12-16 (settings and snake, both boards); open: radar on the T-Embed, at the next board run ([Pending board runs](board-runs-pending.md)).
   - [~] **MTP-02 — stable MTP object handles, faster SendObject, MTP device identity**
     ([spec](../../specs/SPEC-mtp-02-stable-handles.md)): the SD-BUSY-01 board run (2026-12-15) found a
     handle answering 0x2009 once the 64-slot table evicted it (libmtp `mtp-getfile` after a full
     enumeration, gvfs EIO), SendObject at 61 KB/s, and a device libmtp took for plain PTP. The
     handle table is now an index (`mtp_index.c`) over `/data/.mtp/index`, written once per
     record, with no eviction and no handle ever reused in a boot; SendObject payload is
     coalesced into 8 KiB aligned writes (`CONFIG_DUNEOS_MTP_WRITE_BUF`, one SD command each,
     inside the existing `sd/xfer` section); DeviceInfo carries VendorExtensionID 6 and the USB
     strings. Host tests in `tests/host/test_mtp.c`; board run open ([Pending board runs](board-runs-pending.md)).
   - [~] **DEPLOY-01 — `dbt` writes the SD card over MTP, MSC or a mounted directory**
     ([spec](../../specs/SPEC-deploy-01-mtp-msc.md)): `dbt system deploy <gvfs path>` stopped at the first
     file (gvfs-mtp takes only whole-file pushes). `tools/dbt/sdtarget.py` is one SD-root interface
     (a directory, or the board through libmtp loaded by ctypes in `tools/dbt/mtp_libmtp.py`);
     `deploy`, `flash sd`, `buildall` and `system deploy` take `--to`, `--mtp [bus:devnum|serial]` and
     `--force`, and with no target auto-detect (board, MSC drive, a volume holding
     `.dbt-deploy.json`, `.duneos_sd`). A file is replaced by delete then send and skipped when the
     manifest on the card matches; counts are printed and a failure exits non-zero. Host tests use
     a fake backend. Board run open ([Pending board runs](board-runs-pending.md)). Follow-up: a WPD backend so `--mtp` works on Windows.
   - [~] **USB-04 — the T-Embed shows its SD card as a USB drive, safely**
     ([spec](../../specs/SPEC-usb-04-tembed-usb-drive-safe.md)): USB-03 was reverted after a freeze in a
     bulk MSC write. The MSC sector callbacks are now DuneOS's own (`drv_usb_msc_io.c`, linked over
     esp_tinyusb's with `--wrap`): one sector transfer takes the SD command-stream lock with a 1 s
     bound and answers the host with a CHECK CONDITION (NOT READY on a timeout, MEDIUM ERROR on an SD
     error) instead of silence, and a failed write reaches the host on that command; device-side SD
     commands fail (as `EIO`) from the host's first sector transfer until the bus is
     unconfigured (an eject is not seen); the SD command timeout is 2 s so sdspi's busy spin
     cannot trip the task watchdog. **Open item (Q3):** the `-EBUSY` the spec asks of app-facing
     `/sd` calls is not delivered: it needs `api.c`/`symbols.c` to call `duneos_vfs_path_busy()`,
     outside this spec's file scope. The investigation is in
     [`docs/dev/usb-msc-shared-spi.md`](../../docs/dev/usb-msc-shared-spi.md). OTG is the T-Embed default
     (owner decision 2026-12-14): `usb_shell` on the CDC port in every `t-embed-*` profile, no JTAG
     auto-reset (`reboot download`, or the knob at reset). DELIVERED (host/build gates), board run
     open ([Pending board runs](board-runs-pending.md)).
5. **Phase 24.12 moves here** — app-facing contracts must break before a public `.dap` catalogue
   exists, not after.
   - [~] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, one node per bus+CS
     instead of `SPI_SET_CS`; `libst7789` and `libcc1101` migrated. Host and build gates done; board
     run open ([Pending board runs](board-runs-pending.md)).
   - [~] **UART → termios**: `TCGETS`/`TCSETS` on the UART nodes and `<termios.h>` through libdune;
     the board's `default_baud` is the boot value. Host and build gates done; board run open ([Pending board runs](board-runs-pending.md)).
   - [x] **evdev / fbdev review** against the Linux models: recorded in ADR 019, nothing changed.
6. **Flash minimal, assets on SD.**
   - [~] `.dr` images (splash logo, launcher icons, wallpapers) and non-essential apps move to SD.
     Flash keeps only boot-critical apps: the board's shell, splash, launcher, the input / battery /
     log / wifi daemons, settings, and small `bin/` commands (`reboot`, `usbmode` included).
     ASSETS-01 ([`specs/SPEC-assets-01-flash-minimal-sd-assets.md`](../../specs/SPEC-assets-01-flash-minimal-sd-assets.md)):
     DELIVERED (host/build gates), **board run open** (both boards, with and without SD). Owner answers: flash
     also keeps `application.dr` at each carousel size (ICONS-02; the category icons moved to the SD cache), the `wifi` app, and `bqinfo`/`bqprov` on the
     BQ27220 boards; wallpapers live under `/sd/share/wallpapers/` (SETTINGS-08: `dbt` converts `assets/wallpapers/*.png` to panel-sized `.dr` onto the SD tree, never into flash).
   - [x] Flash stays self-sufficient without SD: the launcher lists `/bin`, `/sd/bin` and `/sd/apps`
     together (flash copy wins a name clash), looks every icon up SD-first with a flash / initials
     fallback, and the splash logo is `/sd/etc/splash/logo.dr` with the procedural mark (SPLASH-01)
     as the fallback.
   - [~] `t-embed-gfx` fits its 1 MiB sysbin again (it did not: LittleFS metadata,
     pre-existing). Fixed by ASSETS-01 (assets moved to SD, not a larger `_SYSBIN_SIZE`); CI's
     `dbt system size` step gates every profile. The flash run is in the pending-board-runs list.
7. **T-Embed SD reliability.**
   - [~] Boot logs `sdmmc_send_cmd returned 0x108` with a good card (fix delivered, see SD-01 below). Not the power rail
     (the boot core raises `BOARD_POWERON`, GPIO15, 50 ms before the VFS). Suspect:
     `duneos_vfs_mount_sd()` (`kernel/duneos_kernel/src/vfs.c`) initialises the shared SPI2 bus and
     mounts without first driving the sibling chip-selects high (display CS 41, CC1101 CS 12). Fix:
     bspgen emits the other CS pins of a shared bus, the mount drives them high first. Kernel +
     board change → LEG-37 two-board run.
   - [~] SD-01 ([`specs/SPEC-sd-01-shared-spi-cs.md`](../../specs/SPEC-sd-01-shared-spi-cs.md)): DELIVERED
     (host/build gates, `DUNEOS_SD_SIBLING_CS_PINS` + deselect before `spi_bus_initialize`); board run
     open — board run 2026-12-14: three warm boots OK on both boards; still open, human only: power-off boots and the `subghz_replay` CC1101 probe.
8. **Release flow.**
   - [~] LEG-23 first: the version source (`DUNEOS_VERSION_STRING`, no separate `VERSION` file) and `CHANGELOG.md` are delivered by RELEASE-01; tag `v0.5.0` pushed 2026-12-14 (pre-release).
   - [~] `dbt release`: one merged flashable `.bin` per board (esptool `merge_bin`, offset 0) and an
     ESP Web Tools `manifest.json` — DELIVERED by RELEASE-01 ([spec](../../specs/SPEC-release-01-version-and-dbt-release.md)); board run 2026-12-14: the merged `.bin` boots on both boards; open, human only: the launcher catalogue check.
   - [~] A web-flash page on the existing GitHub Pages site (Chromium-only, Web Serial) — DELIVERED by RELEASE-02 ([spec](../../specs/SPEC-release-02-online-flash.md)): full install and update, online but not announced; board run open.
   - [~] **RELEASE-04 — the release ships the SD tree, image conversion happens on the PC**
     ([spec](../../specs/SPEC-release-04-sd-tree-in-zip.md)): one staged SD tree (apps, `etc/splash/logo.dr`,
     icons) zipped as `-sd.zip` and copied by `system deploy`; the web-flash user got the procedural
     splash because the logo was not in the zip; a card dropped mid-deploy crashed `_convert_etc_pngs`.
     DELIVERED by RELEASE-04; board run open.
   - [~] A downloadable `.dap` catalogue for SD — written by `dbt release` (RELEASE-01), published as `sd.zip` per board (RELEASE-02 [spec](../../specs/SPEC-release-02-online-flash.md); RELEASE-04 [spec](../../specs/SPEC-release-04-sd-tree-in-zip.md) added the icons and the splash logo to it); board run open.
   - [~] RELEASE-03 ([spec](../../specs/SPEC-release-03-flash-page-selector.md)): the web-flash page becomes one form (board / version / mode) over a generated `flash/index.json`, every release laid out under `flash/<version>/<board>/`; board run open. Pages grows by about one board-set per release; a cap or pruning rule is left for when it nears the Pages limit.
   - [~] A tag-triggered GitHub Actions release workflow — DELIVERED by RELEASE-02 ([spec](../../specs/SPEC-release-02-online-flash.md)); ran for `v0.5.0` on 2026-12-14 (release assets for both boards); board run open.
   - [~] `docs/user/flashing.md` points at the web flasher instead of saying it is planned — DELIVERED by RELEASE-02 ([spec](../../specs/SPEC-release-02-online-flash.md)).
9. **Exit criterion — the port inventory.**
   - [x] Every remaining ESP-IDF / Xtensa touchpoint in the kernel, the SDK and dbt: where it is,
     behind which interface, and what the P4 port must rewrite. Phase 28 opens when this list is
     complete; the list becomes Phase 28's plan. DELIVERED by PORT-INV-01
     ([spec](../../specs/SPEC-port-inv-01-port-inventory.md)): [`project/port-inventory.md`](../port-inventory.md),
     gated by `dbt port-inventory --check`.

