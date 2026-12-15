# Build and flash

DuneOS has two build targets that are worth keeping separate in your head:

- the **kernel** (the firmware image that runs FreeRTOS, the loader, the VFS and
  the drivers), built with ESP-IDF / CMake, and
- the **apps** and the **system image** (the `.dap` files plus the LittleFS
  `sysbin` image with `init.yaml`), built with the `dbt` tool.

!!! tip "Just want to run DuneOS?"
    Install a published release from your browser instead:
    [Flash from your browser](../user/web-flash.md). This page is for building
    from source.

`tools/dbt.py` is a thin wrapper over the `tools/dbt/` Python package, and it is
the entry point for almost everything below.

## The interactive TUI

If you'd rather not memorise verbs, run `dbt` with no arguments (or
`python tools/dbt.py tui`) for a full-screen terminal UI that drives everything
on this page — board and port selection, profile switching, building, flashing,
deploying and the test gates — from a single dashboard.

![The dbt dashboard](../assets/screenshots/dbt-dashboard.png)

The left panel lists every action, each with a one-key shortcut; the right panel
streams the command output as it runs. The header shows the active board, port
and ESP-IDF version. The pickers cover the choices you would otherwise pass on
the command line — the board:

![The board picker](../assets/screenshots/dbt-board-picker.png)

and the system profile (every recipe under `profiles/`, with its board):

![The profile picker](../assets/screenshots/dbt-profiles.png)

Everything the TUI does is also a plain CLI verb, documented below — the TUI just
spares you typing them. The rest of this page is the command-line reference.

## Per-developer selection files

A few gitignored one-line files at the repo root select the target, so nobody's
local setup leaks into git:

| File | Purpose |
| --- | --- |
| `.duneos_board` | the active board (e.g. `m5stack-cardputer`) |
| `.duneos_port` | the serial port to flash/monitor (e.g. `/dev/ttyACM0`, `COM13`) |
| `.duneos_sd` | the SD card mount point |

See [Adding a board](adding-a-board.md) for how `.duneos_board` drives the build.

## First-time setup

```bash
echo m5stack-cardputer > .duneos_board
echo /dev/ttyACM0 > .duneos_port
python tools/duneos-bspgen.py boards/m5stack-cardputer/board.yaml
```

`dbt` also offers an interactive wizard for this: `python tools/dbt.py setup`.

### Host C compiler

Besides Python and ESP-IDF, `dbt` needs a **host C compiler** (`gcc` or `clang`) for
icons: `dbt build` of an app with an `icon_svg` validates it, and `dbt system
build/flash/deploy` and `dbt release` render the icon cache, with the very renderer
the device runs (built once into `build/iconrender`). Without a compiler those
commands stop with an error naming this prerequisite; `dbt build` of an app with no
icon needs none.

- **Linux:** `build-essential` (Debian/Ubuntu) or `base-devel` (Arch).
- **macOS:** `xcode-select --install`.
- **Windows:** install [MSYS2](https://www.msys2.org/) and its `mingw-w64` gcc
  (or MinGW-w64), and put its `bin` directory on `PATH`.
- Any other compiler: set `CC` to it (`CC=clang`); it must accept C17.

## Building and flashing the kernel

`dbt` wraps `idf.py` for the kernel so board selection and ports stay
consistent:

```bash
# Build only (no device needed):
python tools/dbt.py flash kernel --build-only

# Build + flash to .duneos_port:
python tools/dbt.py flash kernel

# Flash an already-built image, skipping the rebuild:
python tools/dbt.py flash kernel --flash-only

# Flash and then open the serial monitor:
python tools/dbt.py flash kernel --monitor

# PSRAM-EXEC-01 study build (PSRAM board only): app code runs from PSRAM
python tools/dbt.py flash kernel --psram-exec --build-only
```

`--psram-exec` is a measurement build, never the product. It sets
`DUNEOS_PSRAM_EXEC=1`, which makes the root `CMakeLists.txt` append
`sdkconfig.psram-exec` (`CONFIG_DUNEOS_PSRAM_APP_EXEC=y`) to `SDKCONFIG_DEFAULTS`,
and builds and flashes from its own `build-psram-exec/` and
`build-psram-exec/sdkconfig`, so the default `build/` and the root `sdkconfig` are
never touched (combine it with `--build-only` or `--flash-only` as usual). It exits
before any build on a board whose `board.yaml` declares no PSRAM. The default
`flash kernel` refuses to run when the root `sdkconfig` carries the symbol set to
`y`, and clears a stray `DUNEOS_PSRAM_EXEC` from the environment. See
[App code in PSRAM](psram-app-exec.md).

`flash kernel` and `system flash` share one port resolver
(`tools/dbt/serial_ports.py`), run once per command; both take `--port`. Precedence
is `--port`, then `.duneos_port`, then `DUNEOS_PORT`. An explicit `--port` is used
as given, except that one naming the running DuneOS CDC is refused rather than
swapped for another attached board; the same holds for a configured port that is
listed as the running DuneOS CDC (`303a:4dae`) — a running DuneOS board is never
flashed through its CDC port and never replaced by another attached board. Only a
configured port that is absent from the listing is replaced by the attached
Espressif device (a CDC plus a JTAG board with nothing configured is refused as
ambiguous), and the command prints
what it picked. `.duneos_port` is never rewritten: ACM numbers shift on every
re-enumeration, so on Linux the `/dev/serial/by-id/…` alias is printed and passed
when it exists, and is the value worth saving.

| VID:PID | Class | esptool reset |
| --- | --- | --- |
| `303a:0009` | `rom-download` (after `reboot download`) | `--before no-reset --after watchdog-reset`; the default DTR/RTS reset fails there with `Errno 71` |
| `303a:1001` | `usb-serial-jtag` | default |
| `303a:4dae` | `duneos-cdc` (DuneOS running) | refused: run `reboot download`, retry |

Two devices of one class are refused with both listed; pass `--port`. The
staleness read of `system flash` uses the same port and flags (no reset after) and
never blocks the write; on a ROM port `system flash` then waits (100 ms poll, 5 s
bound) for the device to re-enumerate and be openable before writing, and stops
with a non-zero exit, writing nothing, if it never returns. On Windows ports are `COMn`, matched case-insensitively.

You can still drive ESP-IDF directly (`idf.py build`, `idf.py -p <port> flash
monitor`) — but note that a root `sdkconfig` caches board-specific settings, so
run `idf.py fullclean` when switching boards.

A changed Kconfig default needs no clean: `dbt` (CLI and `dbt tui`) runs every ESP-IDF command with
`KCONFIG_DEFAULTS_POLICY=kconfig`, so an `sdkconfig` entry marked `# default:`
follows the current Kconfig default on the next build, while a value you set in
menuconfig is kept. Export the variable yourself to choose another policy; a
raw `idf.py` call outside `dbt` keeps ESP-IDF's own default.

## Building apps

From an app's directory:

```bash
python tools/dbt.py build          # → <app>.dap
python tools/dbt.py info           # inspect ELF sections/symbols/relocations
python tools/dbt.py deploy /path/to/sd
python tools/dbt.py clean
```

Across all apps: `python tools/dbt.py buildall` and
`python tools/dbt.py cleanall`.

## The system image: `dbt system`

A *system image* is a reproducible build of the flash `sysbin` LittleFS image —
the apps plus `/init.yaml` and other boot assets — described by a **profile**
under `profiles/`. The `dbt system` family manages it:

```bash
python tools/dbt.py system list          # list profiles in profiles/
python tools/dbt.py system use <profile> # set the active profile
python tools/dbt.py system check         # validate profile vs board + app permissions
python tools/dbt.py system build         # build every app in the profile
python tools/dbt.py system flash         # build the image and flash it (uses .duneos_port)
python tools/dbt.py system deploy        # deploy the image contents
python tools/dbt.py system size          # report image/partition sizes
python tools/dbt.py system diff          # diff against what's on the device
```

The flash filesystem mounts at the root (not under `/flash`), so the image's
paths are `/bin`, `/init.yaml`, and so on — see
[Architecture](architecture.md#flash-first-vfs-mounting-at-the-root).

## Other `dbt` verbs

- `python tools/dbt.py new <name>` — scaffold a new app.
- `python tools/dbt.py bspgen` — run the board generator (wrapper over
  `duneos-bspgen.py`).
- `python tools/dbt.py img convert` / `img splash` — convert images to the
  RGB565 asset format / build a splash asset.
- `python tools/dbt.py qemu` — run under QEMU where supported.
- `python tools/dbt.py test` — run the gates the machine can run (see
  `CONTRIBUTING.md` for the full pre-PR gate list).
- `python tools/dbt.py` with no arguments — the full-screen TUI (board picker,
  init editor, build/flash actions).
