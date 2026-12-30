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

# Flash the image as it was built (bootloader, partition table, kernel); it never builds:
python tools/dbt.py flash kernel --flash-only

# Flash and then open the serial monitor:
python tools/dbt.py flash kernel --monitor

# A/B build: app code back in the IRAM exec pool on a board
# whose board.yaml sets psram_app_exec (the T-Embed)
python tools/dbt.py flash kernel --no-psram-exec --build-only
```

App code runs from PSRAM on a board whose `board.yaml` sets `psram_app_exec: true`
(the T-Embed CC1101; [ADR 057](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/057-app-code-in-psram.md)): bspgen writes `CONFIG_DUNEOS_PSRAM_APP_EXEC=y` into
`sdkconfig.board`, and the plain `flash kernel` builds it. Remove the key (or set it to
`false`) and re-run bspgen to drop it for good. `--no-psram-exec` is the A/B build: it
sets `DUNEOS_NO_PSRAM_EXEC=1`, which makes the root `CMakeLists.txt` append
`kconfig/sdkconfig.no-psram-exec` (the symbol off) after the board fragment, and builds and
flashes from its own `build-<board>.no-psram-exec/` and its `sdkconfig`, so the board's
default build directory is never touched (combine it with `--build-only` or
`--flash-only` as usual). It exits before any build on a board whose `board.yaml` does
not set `psram_app_exec: true`, and the default `flash kernel` clears a stray
`DUNEOS_NO_PSRAM_EXEC` from the environment. A build directory configured before the key
changed is refused by the stale-`sdkconfig` check; delete that directory once. See
[App code in PSRAM](psram-app-exec.md).

### DuneOS's own scheduler on an ESP32-S3

`flash kernel --sched dsched` builds the kernel on DuneOS's scheduler instead of FreeRTOS, into `build-<board>.dsched/`;
`dbt qemu --sched dsched` runs it on the emulated board. It is a trial: no board uses it by default, and it exists for the
ESP32-S3 only. It combines with `--conformance`. Apps, the system image and `/data` are the same for both kernels.

- ESP-IDF's own code still calls FreeRTOS. An adapter (`platform/esp_idf/sched/freertos`) answers those calls and nothing
  else. `platform/esp_idf/sched/ledger.yaml` lists them by library; each build prints how many are left and refuses a new
  one. Kernel code never adds one: it uses `duneos/osal.h`.
- The first C code of the chip is ESP-IDF's. `DUNEOS_OWN_CHIP_START=1` in the environment chooses DuneOS's own, in
  `build-<board>.dsched-own/`; it does not run on a real ESP32-S3 yet. `dbt` prints which start the image has.
- The build refuses an image where an interrupt that comes during a flash write can reach the flash, and prints the calls
  that lead there. The function needs `IRAM_ATTR` or a line in the adapter's `linker.lf`.
- An interrupt handler written in C gets level 1. `esp_intr_alloc()` with level 2 or 3 only is refused, with a log line
  that gives the source.
- **A kernel that does not start gives the chip back.** After three failed starts in a row the board enters the ROM's
  download mode by itself, and `flash kernel` works as usual. A start fails when a panic or a watchdog ends it, or when no
  PC has opened the board's USB device within a minute: without a PC, the board is in download mode after three minutes.
  A power cycle starts the count again.

### Measurement and 240 MHz builds

`flash kernel --measure` builds a kernel that measures itself (interrupt-off time per core, interrupt-to-task latency, idle time, flash stops) into `build-<board>.measure/`. `--cpu-trial 240` or `240dfs` (dynamic frequency) runs the CPU at 240 MHz instead of 160, into `build-<board>.cpu240/` or `.cpu240dfs/`; the two flags combine. `--measure-gpio PIN` names a free pad for the GPIO latency probe (none is chosen by default). Results are `measure:` lines in `/run/measure` after `echo dump > /tmp/measure.ctl`. These are test kernels: no profile, board file or release selects them, and they do not combine with `--net-tune` or `--no-psram-exec`.

`flash kernel` and `system flash` share one port resolver
(`tools/dbt/serial_ports.py`); both take `--port`. `system flash` also runs it once
before building, so a stale `--port` is refused before the build, and again at flash
time. Precedence
is `--port`, then `.duneos_port`, then `DUNEOS_PORT`. An explicit `--port` that
is listed is used as given; one that is not listed while Espressif ports are attached
is refused, and the message names the ports to use. A running DuneOS CDC (`303a:4dae`) named by `--port`, configured and
listed, or the sole Espressif device is never flashed through its CDC port: the
command first takes it to download mode (below) and flashes the ROM device that
appears, and it never swaps a named board for another attached one. It is refused
instead when a ROM device is already attached, when two CDC boards are attached,
or for a CDC plus a JTAG board with nothing configured (ambiguous). Only a
configured port that is absent from the listing is replaced by the attached
Espressif device, and the command prints
what it picked. `.duneos_port` is never rewritten: ACM numbers shift on every
re-enumeration, so on Linux the `/dev/serial/by-id/…` alias is printed and passed
when it exists, and is the value worth saving.

| VID:PID | Class | esptool reset |
| --- | --- | --- |
| `303a:0009` | `rom-download` (after `reboot download`) | `--before no-reset --after watchdog-reset`; the default DTR/RTS reset fails there with `Errno 71` |
| `303a:1001` | `usb-serial-jtag` | default reset before, `--after watchdog-reset` after the write (below) |
| `303a:4dae` | `duneos-cdc` (DuneOS running) | none: taken to ROM download first (`board_reset.py`): `reboot download` typed at 115200 baud, wait 3 s for the ROM port, else the 1200-baud touch, wait 10 s; the ROM device is then flashed as above. Neither working is a non-zero exit that names the button fallback |

A board on its USB-Serial/JTAG port (the CardPuter) must leave a flash through a watchdog reset.
esptool's default hard reset, `--after hard-reset`, can leave an ESP32-S3 in its ROM loader with USB
protocol errors: the port still enumerates but the application never starts, and only a reset by hand
(the board's reset button, or a power cycle) brings it back. `flash kernel`, `system flash` and
`tools/netref/netref.py` therefore pass `--after watchdog-reset` on that port class, and `flash kernel`
calls esptool itself there, as it does for the ROM port. A board that has no reset button within
reach (a battery covering it) is the case to avoid: flash it through the shell's `reboot download`
route, and if a board is left in its ROM loader anyway, hold its download key at power-up or reset it
by hand, then flash again.

Two devices of one class are refused with both listed; pass `--port`. On a ROM download
port `system flash` makes **one** esptool session, the write, and skips the kernel
staleness read (it prints one line saying so): a ROM USB-OTG chip cannot be reset by
software, and a second session re-enumerates it so that the write that follows can find
the loader silent (`No serial data received`). On the other port classes the staleness
read still runs first, with the same flags and no reset after, and never blocks the
write. If the write fails on a ROM port, `system flash` makes at most one more
read-only esptool call with the same flags (`--before no-reset --after watchdog-reset`)
and exits non-zero with a message that names the port and says the board was in ROM
download mode; when that call fails too, the message says to reset the board by hand
or power-cycle it, that the sysbin may be incomplete and must be flashed again, and
not to retry with a default (DTR/RTS) reset on that port. There is no retry loop. On
Windows ports are `COMn`, matched case-insensitively.

#### Native-USB recovery touch

`dbt reboot [--download] [--port P | --usb PATH] [--wait-prompt]` runs the same two steps by itself (plain: the
shell command `reboot`, then the 2400-baud touch, then waits for the CDC port to
vanish and return; USB-Serial-JTAG, ROM and non-Espressif targets are refused with
no serial write). The touch is a DTR falling edge while the last line-coding rate
is exactly 1200 (download) or 2400 (plain reboot). The kernel decides it in the
TinyUSB task, with no lock and no ESP-IDF shutdown handler (ROM software reset), so
it works while `usb_shell` is blocked; it does not work while the TinyUSB task
itself is stuck. The pure state machine is
`kernel/duneos_kernel/src/drivers/usb/usb_touch.c`, tested by
`tests/host/test_usb_touch.c`; any other rate, esptool's 115200 reset sequence and
a terminal opened and closed never fire it. Constants and flow:
`tools/dbt/board_reset.py`.

You can still drive ESP-IDF directly (`idf.py build`, `idf.py -p <port> flash
monitor`) — but note that a raw `idf.py` uses `build/` and the root `sdkconfig`,
which cache board-specific settings, so run `idf.py fullclean` when switching
boards. `dbt flash kernel` does not: it builds each board in its own
`build-<board>/` with its own `sdkconfig` (roughly 200-400 MB per board), so
switching `.duneos_board` needs no clean. A root `sdkconfig` or `build/` left by
an older checkout is ignored; `dbt` prints the command that removes them.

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
python tools/dbt.py deploy /path/to/sd      # or --mtp, or no path to auto-detect the target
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

A profile can name a set of apps once as a *group* (`{ group: base }`, defined in
`profiles/groups/`); every verb above sees the group's members, and an image that does not fit
is refused with the group named, never trimmed. See
[system images](dbt/system-images.md#app-groups).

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
