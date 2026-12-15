Status: DELIVERED
Blocking questions: none
Files scope: apps/user/settings/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_settings_model.c, profiles/t-embed-gfx/profile.yaml, profiles/cardputer-contest/profile.yaml, ROADMAP.md, docs/backlog.md, specs/SPEC-settings-01-settings-app.md
Depends on: SPEC-input-02-wifi-intents
Priority: 3

# SPEC — SETTINGS-01: a hardware-aware Settings app (shell + panels that need no new interface)

## Context

- No settings app exists (the only "Settings" is a dbt TUI menu, `ROADMAP.md:468`).
- **Persisted state.** `/data` is the `userdata` LittleFS partition, survives a reflash (`vfs.c:34-35`, `:164-191`), best-effort (`:408`). `wifi_daemon` writes `/data/wifi/known.yaml` (`wifi_daemon.c:41-42`). No `duneos_data_path()`; only `duneos_config_path()` → read-only `/etc/<app>/config.yaml` (`libdune_sys.c:154-162`); backlog `docs/backlog.md:32`.
- **Runtime capability queries.** `/board.info` is written only `#ifdef DUNEOS_HAVE_DISPLAY` (`vfs.c:309`, `:423-427`): `board:`, display geometry and pins, `i2c0_*`; no version, sd, battery, wifi, psram or backlight key. `INPUT_GET_TOPOLOGY` is read-only, compile-time (`input_ioctl.h:30`, `:117-150`). Exported: `duneos_vfs_list_mounts`, `duneos_vfs_sd_available` (`libdune.h:151-153`), `duneos_fs_info` (`symbols.c:311`), `duneos_meminfo` (`symbols.c:294`), `esp_restart` (`symbols.c:292`), `duneos_supervisor_list_slots` (`libdune.h:138`). `DUNEOS_HAS_SD` is compile-time only: "no slot" and "no card" look the same at runtime.
- **Backlight.** Both boards declare a plain `bl_pin` (CardPuter `board.yaml:120` = 38, T-Embed `board.yaml:93` = 21); the kernel only drives it high (`st7789_hw.c:43-44`, `:117-118`). No LEDC/PWM in `kernel/` or `arch/` (ADR 021 Proposed); no brightness ioctl in `fb_ioctl.h`/`disp_ioctl.h`.
- **SD.** Mounted once at boot, `format_if_mount_failed = false` (`vfs.c:242-301`); no unmount/format/remount/card-info export. On the T-Embed the SD mount owns `spi_bus_initialize` on the shared SPI2 (`vfs.c:283-291`).
- **Version.** `DUNEOS_VERSION_STRING "0.3.0"`, `DUNEOS_ABI_VERSION 3` are compile-time (`abi.h:23-24`), klog only (`main.c:168`); backlog `:41`. The runtime ABI integer is in the API table (`api.c:223` `.version`), no libdune accessor.
- **Time.** No RTC; only `gettimeofday` exported (`api.c:273`); no `settimeofday`, no SNTP (backlog `:40`); the status bar shows UTC only when epoch > 1700000000 (`ui_statusbar.c:72-83`).
- **Ambient state (ADR 027).** `/tmp/battery`, `/tmp/state/wifi`, `/tmp/state/kbd`, `/tmp/state/stack` (`ambient.h:24-27`); missing file = feature off (`ambient.h:7`).
- **Navigation.** The launcher hands off with `duneos_supervisor_chain()` (`launcher.c:241`, ADR 031), which Settings can use to open `wifi.dap`. INPUT-02 (branch `factory/input-02-wifi-intents`) adds `ui_action_menu` (caller-owned, no malloc) and MENU = knob hold. Layout derives from `ui_size()` (ADR 024).
- **Memory.** CardPuter no PSRAM, app arena 64 KB (`sdkconfig.defaults:110`); wifi/launcher declare `heap_size: 8192`; a full RGB565 frame (64.8 KB / 108.8 KB) does not fit the arena.

## Panel table

Classes: 1 = possible now, no kernel/daemon/SDK/cross-app interface change; 2 = needs a new interface; 3 = depends on a phase not started.

| Panel / item | Runtime source | Class | Prerequisite |
| --- | --- | --- | --- |
| About: board, ABI version, app version, uptime | `/board.info` `board:`; API `.version`; `CLOCK_MONOTONIC` | 1 | — |
| About: kernel version string | none | 2 | SETTINGS-03 |
| Memory: free / largest / low-water | `duneos_meminfo` | 1 | — |
| Display: geometry, rotation, driver (read-only) | `/board.info` | 1 | — |
| Display: brightness / backlight off | none | 2 | SETTINGS-04 |
| Storage: each mount, used/free | `duneos_vfs_list_mounts` + `duneos_fs_info` | 1 | — |
| SD: present + capacity/free | `duneos_vfs_sd_available` + `duneos_fs_info("/sd")` | 1 | — ("card present" only) |
| SD: card info, eject, format, remount | none | 2 | SETTINGS-05 |
| Battery: %, mV, charging | `/tmp/battery` | 1 | — |
| Network: state, SSID, RSSI, known count, "Open Wi-Fi" | `/tmp/state/wifi`, `/data/wifi/known.yaml`, `wifi.dap` installed | 1 | — (join/forget stay in `wifi`) |
| Input: topology readout | `INPUT_GET_TOPOLOGY` + `duneos_input_intent_label` | 1 | INPUT-02 |
| Input: encoder invert, long-press delay | none | 2 | SETTINGS-02 + SETTINGS-07 |
| Time: UTC or "not set" | `gettimeofday` | 1 | — |
| Time: set, SNTP, timezone | none | 2 | SETTINGS-06 |
| Wallpaper | none | 2 | SETTINGS-02 + SETTINGS-08 |
| Restart device | `esp_restart` | 1 | — |
| Persisted preferences | `/data` | 2 | SETTINGS-02 |
| Sleep / screen timeout | none | 3 | Phase 31 + SETTINGS-04 |
| Audio volume | none | 3 | 6bis.3 |
| Status LED | none | 3 | a driver phase |

## Phased plan

- **SETTINGS-01 (this spec)** — app shell + every class-1 row, read-only except "Open Wi-Fi" (chain) and "Restart".
- **SETTINGS-02** — `duneos_data_path()` in libdune, `/data/settings/` prefs format, fallback without `/data`.
- **SETTINGS-03** — `board.info` gains `version:` and capability keys (`sd_slot`, `battery`, `wifi`, `psram`, `backlight`), written on display-less boards too; done with backlog `:26`.
- **SETTINGS-04** — backlight: kernel LEDC on `bl_pin`, board.yaml PWM/polarity key, ioctl, boot re-apply from prefs; LEG-37 on both boards.
- **SETTINGS-05** — SD eject/format/info/remount, refusing while fds are open, never freeing a shared SPI bus.
- **SETTINGS-06** — time: `settimeofday` export, SNTP in `wifi_daemon`, timezone pref in `ui_statusbar`.
- **SETTINGS-07** — input prefs (encoder invert, `long_ms`) in `libinput`.
- **SETTINGS-08** — streamed wallpaper in the launcher.

## Scope

New app `apps/user/settings/` (manifest, sources, icon); a pure host-compiled model unit (board.info lookup, panel visibility from a capability snapshot, size/uptime formatting, "time not set"); `tests/host/test_settings_model.c` in `tests/host/Makefile` (binary in `tests/host/.gitignore`); the app in `t-embed-gfx` and `cardputer-contest`; a ROADMAP entry listing SETTINGS-01 to 08.

## Acceptance criteria

- [x] AC1 — `apps/user/settings/duneos.yaml`: `heap_size` > 0 and ≤ 8192 (always spawned), `capabilities: [display]`, permissions FS_READ | INPUT only.
- [x] AC2 — `git diff main -- kernel/ arch/ libdune/ lib/ sdk/ main/ boards/ tools/` is empty; `abi.h` unchanged.
- [x] AC3 — `make -C tests/host test_settings_model && tests/host/test_settings_model` exits 0, listed in `TESTS`, covering: (a) board.info lookup — hit, missing key, prefix key (`display` vs `display_bl`), truncated last line; (b) visibility — Battery hidden without `/tmp/battery`, SD row hidden when `sd_available` is false, Network hidden without `/tmp/state/wifi` and without an installed `wifi.dap`, Input and About always shown; (c) byte formatting across B/KiB/MiB/GiB; (d) uptime at 0 s, 59 s, 3600 s, > 1 day; (e) epoch 0 → "not set", 1700000000 → set.
- [x] AC4 — `python3 tools/dbt.py test` green; pytest green.
- [x] AC5 — `dbt build` of the app succeeds for `m5stack-cardputer` and `lilygo-t-embed-cc1101` with zero warnings from `apps/user/settings/**` (amended by the PO, 2026-12-08: the 3 pre-existing `sdk/display/libst7789.c` warnings pulled in by the `display` capability are out of scope and tracked as a follow-up).
- [x] AC6 — No literal pixel coordinate or panel size: layout from `ui_size()`/theme metrics (ADR 024); every numeric literal in a draw call is a glyph cell (8), a theme field or a fraction of the screen.
- [x] AC7 — `grep -n DUNEOS_VERSION_STRING apps/user/settings` is empty; the ABI shown comes from the API table.
- [x] AC8 — `.text`+`.literal`, `.rodata`, `.data`, `.bss` of `settings.dap` for both boards recorded in ROADMAP; `.text`+`.literal` ≤ `wifi.dap` on the same commit and board; `.bss` ≤ 1024 B.
- [ ] AC9 — **board-only, CardPuter**: Up/Down move, Enter opens, Esc back then exit; About, Memory, Display (240×135), Storage, Battery, Network, Input ("keyboard: yes"), Time, Restart reachable; no clipped line.
- [ ] AC10 — **board-only, T-Embed**: one row per detent, press opens, side key back, MENU hold on a panel with an action opens `ui_action_menu`; Display 320×170; Input "keyboard: no" with knob/press/side-key intents; no clipped line.
- [ ] AC11 — **board-only**: no SD at boot → no `/sd` in Storage; no `/tmp/battery` → no Battery panel; no `wifi.dap` and no `/tmp/state/wifi` → no Network panel.
- [ ] AC12 — **board-only, CardPuter**: "Open Wi-Fi" chains to `wifi.dap`; exiting wifi relaunches Settings (ADR 031).
- [ ] AC13 — **board-only, both**: "Restart" asks for confirmation (VALIDATE confirms, BACK cancels).
- [ ] AC14 — **board-only, CardPuter**: every panel opened in turn then exit leaves no `alloc`/`ENOMEM` in `klog`; `free` back to its pre-launch figure within 512 B.
- [x] AC15 — ROADMAP.md carries SETTINGS-01 (AC9-AC14 unchecked until run) and SETTINGS-02 to 08 with prerequisites.

## Out of scope

Class-2/3 rows; any write to `/data` or `/etc`; kernel, arch, libdune, `sdk/`, `lib/`; board.yaml and bspgen outputs; ABI; wifi's own actions; the launcher beyond the manifest.

## Risks

- Captured mode if `heap_size` is dropped — AC1.
- `static` read buffers can fail `api_read` pointer validation — use stack buffers.
- `duneos_fs_info("/sd")` is slow on the T-Embed's shared SPI2 — query on panel entry, not per redraw.
- "Hardware-aware" is approximate until SETTINGS-03 (missing ambient file = service not running) — the UI must not claim the board lacks the hardware.
- `disp.h:39` and `st7789.h:11` still say `/flash/board.info`; the file is `/board.info`.
- INPUT-02 not merged → dependency fails; MENU fires on release, not at 600 ms.
- LEG-37: AC9/AC10 on both boards before merge.

## Open questions

- Q1 — Capability detection runtime only, or also compile-time `<duneos/board.h>`?
  Default: runtime only (ADR 024 portable binary); compile-time facts wait for SETTINGS-03.
  Answer: default — runtime only (ADR 024 portable binary); compile-time facts wait for SETTINGS-03. (PO, 2026-12-08)
- Q2 — Top-level list: reuse `ui_action_menu` or a new `sdk/ui` list widget?
  Default: reuse `ui_action_menu` (keeps `sdk/` untouched; why INPUT-02 is a dependency).
  Answer: default — reuse `ui_action_menu` (keeps `sdk/` untouched; why INPUT-02 is a dependency). (PO, 2026-12-08)
- Q3 — Unsupported panel: hidden or greyed with a reason?
  Default: hidden.
  Answer: default — hidden. (PO, 2026-12-08)
- Q4 — Which profiles ship Settings?
  Default: `t-embed-gfx` and `cardputer-contest`.
  Answer: default — `t-embed-gfx` and `cardputer-contest`. (PO, 2026-12-08)
- Q5 — Launcher icon (ADR 023) required?
  Default: yes, `apps/user/settings/icon.png`.
  Answer: default — yes, `apps/user/settings/icon.png`. (PO, 2026-12-08)
- Q6 — AC8 ceiling: measured `wifi.dap` or an absolute figure?
  Default: measured `wifi.dap`.
  Answer: default — measured `wifi.dap`. (PO, 2026-12-08)
- Q7 — Pull SETTINGS-02 (writable prefs) into SETTINGS-01?
  Default: no.
  Answer: default — no. (PO, 2026-12-08)
- Q8 — Order of SETTINGS-02 to 08?
  Default: 02 → 03 → 04 → 06 → 05 → 07 → 08.
  Answer: default — 02 → 03 → 04 → 06 → 05 → 07 → 08. (PO, 2026-12-08)

## PO decisions after verification 1 (2026-12-08)

- AC5 reworded to the app's own sources (above); the libst7789.c warnings are a follow-up item.
- `leave()` (hand-off to `launcher.dap` when Settings runs with `restart: always`) is kept as is. Its side effects — launcher relaunched with `restart: no`, the watch left armed launcher→settings, a restart loop if `launcher.dap` is absent, a second launcher when run from a shell — are recorded and checked during the AC12 board run; the real fix belongs to ADR 031 (deeper return path).

## Measurements

Moved verbatim from `ROADMAP.md`; the roadmap entry keeps a one-line summary and the link.

  Sizes, `xtensa-esp32s3-elf-size -A`, bytes (`.text` already holds `.literal` after `ld -r`;
  `.rodata` is `.rodata` + `.rodata.str1.1`), measured against `wifi.dap` built from the same tree:

  | board | app | `.text`+`.literal` | `.rodata` | `.data` | `.bss` |
  | --- | --- | --- | --- | --- | --- |
  | lilygo-t-embed-cc1101 | settings | 14202 | 2132 | 0 | 60 |
  | lilygo-t-embed-cc1101 | wifi | 14210 | 1980 | 0 | 3588 |
  | m5stack-cardputer | settings | 14694 | 2159 | 0 | 60 |
  | m5stack-cardputer | wifi | 14702 | 2007 | 0 | 3588 |

  The 8 B of `.text` headroom on both boards is why the known-network count reuses
  `sdk/net/known_yaml.c` and stops there: another hand-rolled reader of that file is what
  the shared parser was written to end.
