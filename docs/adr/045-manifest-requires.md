# ADR 045 — Manifest `requires:`: an app declares what it needs, and is warned about, never hidden

**Status:** Accepted · 2026-12-08

## Context

Some apps run on one board and not another for reasons the build cannot see:
MicroPython and an SSH shell want PSRAM, a Sub-GHz scanner wants a CC1101.
[ADR 035](035-micropython-app.md) proposed a `requires: [psram]` list that
keeps such an app out of the image on a no-PSRAM board, so it never shows up
in the launcher there. That makes the board decide silently what the user may
try, and a missing app reads exactly like a broken install.

[ADR 006](006-manifest-extensibility.md) is the basis this rests on: the loader
ignores manifest fields it does not know, an optional field needs no ABI bump,
and every field must document its default.

## Decision

**An app declares its needs in an optional `requires:` mapping. A board that
does not meet them gets a warning — at deploy, at image staging and before
launch — and never loses the app.**

```yaml
requires:
  psram: true        # met when the board has PSRAM (board.info psram > 0)
  min_heap: 65536    # bytes of free 8-bit heap the board reported at boot
  keyboard: true     # met when the board's input topology has a keyboard
  display: true      # a capability token from tools/dbt/capabilities.py
  radio: cc1101      # a token with a value: met when the board's driver matches
```

| Key | Type | Default (absent) | Checked by |
|---|---|---|---|
| `requires` | mapping | `{}` — no requirement | — |
| `psram` | bool | `false` | `dbt` (board.yaml `psram_size_mb`) and the launcher (`/board.info` `psram:`) |
| `min_heap` | non-negative 32-bit int, bytes | `0` | the launcher only, against `/board.info` `heap:` |
| `keyboard` | bool | `false` | `dbt` via `input_map.topology()` (board.yaml `keyboard_matrix` or `keyboard`), the launcher via `ioctl(INPUT_GET_TOPOLOGY)` `INPUT_TOPO_KEYBOARD`; an unmet app also carries a warning marker in the launcher grid (REQ-02) |
| `<token>` | `true`, `false` or a driver string | not required | `dbt` only, against the board.yaml key `CAPABILITY_MAP` names |

- **Warn, never hide.** `dbt deploy`, `dbt system flash` staging and
  `dbt system check` print a `⚠` line naming the app and the unmet need, and
  their exit codes do not change. The launcher keeps listing the app and asks
  "run anyway?" before launching it. Nothing is skipped on the strength of
  `requires`.
- **Per app, no central table.** Each manifest carries its own needs; there is
  no list of which app runs where.
- **The board facts are vendor-neutral.** The kernel writes `/board.info` on
  every board with `psram: <MB>` (from board.yaml via bspgen's
  `DUNEOS_PSRAM_SIZE_MB`) and `heap: <bytes>` (free 8-bit heap measured when
  the file is written), as its first lines after `board:`. `min_heap` is
  therefore a device-side check: no static heap fact exists for `dbt` to read.
- **Unknown keys.** `dbt` warns about a key that is neither `psram`,
  `min_heap`, `keyboard` nor a known capability token, so a typo is visible. libappmeta
  and the launcher ignore it, per ADR 006.
- **Missing facts are not failures.** A `/board.info` that is absent or lacks
  a key (an older kernel) produces no warning: the launcher cannot claim an
  incompatibility it cannot see, and logs the gap instead. The same holds for
  `keyboard` when the topology query answers version 0 (no input driver, or a
  version libinput discards).
- **A token is for apps that build without the hardware.** An app that lists a
  capability under `capabilities:` is still not built on a board lacking it
  (`CapabilityMissing`, [ADR 014](014-capability-resolution.md)); `requires`
  does not change that. A `requires` token is what an app declares when it
  compiles everywhere but only works where the hardware is.

This supersedes the "keeps `micropython.dap` out of the flash/SD set" bullet of
ADR 035 (lines 28-30): MicroPython declares `requires: {psram: true}` and is
warned about on a no-PSRAM board.

## Consequences

- The kernel, the loader and `DUNEOS_ABI_VERSION` are untouched in how they
  treat the manifest: the kernel never parses `requires`.
- `/board.info` is now written on display-less boards too, which puts its
  write on their boot path (LEG-37) and adds one LittleFS write per boot.
- The PSRAM fact comes from board.yaml, not from what the chip initialised. A
  declared PSRAM that fails at boot still reads as present.

## Alternatives

- **ADR 035's list form `[psram]`.** Cannot carry a value (`min_heap`,
  `radio: cc1101`); rejected for a mapping.
- **Hide unmet apps.** The behaviour this ADR exists to forbid.
- **A static heap key in board.yaml.** Would let `dbt` check `min_heap`, but
  free heap depends on what the image runs at boot; a measured value is the
  honest one.

## Addendum - SETTINGS-03: the capability keys

`/board.info` stays written by the kernel (`write_board_info()` in `vfs.c`, text
built by the pure, header-only `board_info.h`), on every board, at every boot, to `/` and to
`/sd` when a card is mounted. Every capability fact is a bspgen-generated
`board_config.h` macro, always defined as 0 or 1 and used as a C initialiser value in `vfs.c`, so a
misspelt name fails to compile instead of reading as false. A
fact says what board.yaml declares, not what a probe found: `battery: true`
with the gauge daemon stopped is "service off", not "no hardware".

| Key | Position | Source | Written |
| --- | --- | --- | --- |
| `board` | 1 | `DUNEOS_BOARD_NAME` | always |
| `psram` | 2 | `DUNEOS_PSRAM_SIZE_MB`, decimal MB, `0` = none | always |
| `heap` | 3 | free internal heap measured at boot, bytes | always |
| `version` | 4 | `DUNEOS_VERSION_STRING` (`abi.h`) | always |
| `sd_slot` | 5 | `DUNEOS_HAS_SD` (board.yaml `has_sd`, default true) | always, `true`/`false` |
| `battery` | 6 | `DUNEOS_HAS_BATTERY` (a `battery:` section, any type) | always, `true`/`false` |
| `wifi` | 7 | `DUNEOS_HAS_WIFI` (`wifi: true`) | always, `true`/`false` |
| `backlight` | 8 | `DUNEOS_HAS_BACKLIGHT` (`display.bl_pin` >= 0) | always, `true`/`false` |
| `display`, `width`, ... `display_bus_shared` | after `backlight` | `DUNEOS_DISPLAY_*` | `DUNEOS_HAVE_DISPLAY` |
| `i2c0_scl`, `i2c0_sda` | last | `DUNEOS_I2C0_*_PIN` | `CONFIG_DUNEOS_DRV_I2C` |

The head (`board`, `psram`, `heap`) stays first and under 160 bytes: the
launcher reads only that much. The file stays under 768 bytes, Settings' read
cap (`test_board_info`). The launcher's `requires` check does not learn the new
keys.

## Addendum - FLASH-BOOT-01: the file is written when a fact changed

"At every boot" above meant a rewrite of `/` on every boot: 2 to 3 LittleFS programs
each time and, every fifth or sixth boot, a compaction of the root log (2 more
erases), which also moved where `stat()` and `readdir()` find the files. The kernel now
reads `/board.info` and `/sd/board.info` first (`board_info_cmp_emit()` and `board_info_cmp_end()`, `board_info.c`)
and writes only when the file is missing or unreadable, when any line other than `heap:`
differs from the text `board_info_format()` would produce, or when `heap:` differs by
`BOARD_INFO_HEAP_TOLERANCE` (4096 B) or more. A rewrite is still the whole formatter
output, so the file is always byte-for-byte what a fresh write gives.

Consequence for `min_heap`: `heap:` is the free heap of the boot that last wrote the
file, accurate to 4 KiB, not of the current boot. No in-tree manifest sets `min_heap`;
a threshold finer than 4 KiB cannot be told from the noise of what the image runs at
boot. The check runs on `main_task` before the deepest point of the boot, so
`write_board_info` is held to a frame at most 64 B above its former size, with no new
callee frame above 64 B (LEG-37). `tests/host/test_flash_boot.c` runs ten boots over a
counting flash with the shipped LittleFS and asserts no program and no erase after the
first.
