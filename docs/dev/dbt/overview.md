# The `dbt` tool

`dbt` — the **DuneBuild Tool** — is the single entry point for building, flashing
and testing DuneOS. Apps, the kernel, the system image, the board generator, the
QEMU bench and the test gates are all driven through it, so you rarely need to
reach for `idf.py`, `cmake` or a raw toolchain directly.

```bash
python tools/dbt.py <verb> [args]
```

Run it with **no arguments** and it launches [the full-screen TUI](../build-and-flash.md)
(board picker, profile picker, build/flash/test actions). Every verb below is
also one of the TUI's actions — the TUI just spares you typing them.

This page is the command-line reference. The related dbt pages are
[system images & profiles](system-images.md) and [testing & gates](testing.md).

## The venv bootstrap

`tools/dbt.py` is a thin launcher. On first run — or any time it is invoked by a
Python interpreter that is not already inside the dbt venv — it:

1. creates a dedicated virtualenv at `tools/.dbt-venv/` (gitignored),
2. `pip install`s the tool's dependencies pinned by `tools/constraints.txt`,
3. re-execs itself with the venv's Python.

Subsequent runs detect the venv (via `sys.prefix`) and the already-importable
dependencies, so they start instantly with no network access. The pinned
dependencies are `littlefs-python`, `esptool`, `rich`, `pyyaml`, `textual`,
`Pillow` and `pytest`; every one of them also needs a pin in
`tools/constraints.txt`, which a test enforces.

!!! warning "Do not shell out to `tools/dbt.py` from a test"
    The bootstrap runs whenever the caller is outside `tools/.dbt-venv`, which is
    exactly CI's case: it would hit PyPI and write a venv into the tree. Tests
    enter through `dbt.cli.main()` with `PYTHONPATH=tools` instead.

## Per-developer state files

A handful of gitignored, one-line files at the repo root hold each developer's
local selection, so nobody's setup leaks into git:

| File | Written by | Purpose |
| --- | --- | --- |
| `.duneos_board` | `dbt setup`, `dbt system use` | the active board (e.g. `m5stack-cardputer`) |
| `.duneos_port` | `dbt setup` | the serial port to flash/monitor (e.g. `/dev/ttyACM0`, `COM13`). Flash commands re-resolve it against the attached ports and never rewrite it; a `/dev/serial/by-id/…` path survives re-enumeration ([flashing](../build-and-flash.md)) |
| `.duneos_profile` | `dbt system use` | the active system-image profile |
| `.duneos_idf` | `dbt setup` | the ESP-IDF v6.1.x root, when auto-detection needs a hint |
| `.duneos_sd` | hand-edited | the SD card mount point |

`.duneos_board` drives the whole build — see [Adding a board](../adding-a-board.md).

## Verb reference

| Verb | Purpose | Key flags / arguments |
| --- | --- | --- |
| *(none)* | Launch the full-screen TUI | — |
| `setup` | Interactive wizard: board → port → ESP-IDF, then runs bspgen | — |
| `bspgen [board]` | Generate the BSP files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) | `--all`, `--list`, `--dry-run` |
| `flash kernel` | Build + flash the kernel (wraps `idf.py`) in `build-<board>/`, one directory and `sdkconfig` per board | `--build-only`, `--flash-only`, `--monitor` |
| `reboot` | Reboot a running DuneOS board over USB: shell command, then the 1200/2400-baud touch ([build and flash](../build-and-flash.md#native-usb-recovery-touch)) | `--download`, `--port` / `--usb`, `--wait-prompt` |
| `shell <verb>` | Drive a running board's serial shell with no person: `run`, `wait`, `klog`, `script` ([below](#shell-subcommands)) | `--port` / `--usb`, `--timeout`, `--interrupt-after` |
| `flash sd [path]` | Build every app and deploy to an SD card | `--to`, `--mtp [bus:devnum or serial]`, `--serial [port]`, `--port`, `--baud`, `--force` |
| `new <name>` | Scaffold a new app (`.c` + `duneos.yaml`) from a template | *(positional)* `name` |
| `build` | Build the app in the current directory → `<app>.dap` | — |
| `info` | Show the built ELF's manifest, memory footprint, undefined symbols and relocations | — |
| `deploy [path]` | Copy the built app to an SD card | `--elf`, `--bin`, `--to`, `--mtp`, `--serial [port]`, `--port`, `--baud`, `--force` |
| `clean` | Remove the current app's build artefacts | — |
| `buildall [path]` | Build every app under `apps/system` + `apps/user` (deploy if `path`, `--to` or `--mtp` is given) | `--clean`, `--to`, `--mtp`, `--serial [port]`, `--force` |
| `cleanall` | Remove build artefacts for all apps | — |
| `qemu` | Boot the image under QEMU and assert the boot + `.dap` load sequence | `--board`, `--build-dir`, `--timeout`, `--no-build`, `--payload`, `--quiet`, `--gdb-port`, `--no-gdb-diag` |
| `test` | Run the pre-PR gates the machine can run | `--fuzz`, `--qemu`, `--allow-missing` |
| `posix` | Regenerate the POSIX conformance page ([POSIX conformance](../posix-conformance.md)) from `symbols.c`, libdune and the recorded header probe | `--check` (stale page exits non-zero), `--probe` (rebuild the probe record, needs `xtensa-esp32s3-elf-gcc`), `--out`, `--record <transcript> --board <board>` (store a conformance-suite run in the results file; `--results` picks another file, `--kernel` notes the kernel commit) |
| `port-inventory` | Print `path:line:kind` for every ESP-IDF/FreeRTOS/Xtensa touchpoint; `--check` fails when the committed inventory (`project/port-inventory.md`) disagrees with the scan | `--check` |
| `deps` | Check `third_party/DEPENDENCIES.yaml` against the tree, the submodule worktrees (clean, at their recorded commit) and the ESP-IDF install (`--check`), or print the per-board size and import report of the WiFi blob (`deps report --board <board>`) | `--check`, `report`, `--board`, `--idf` |
| `system <verb>` | Compose, validate and flash an image from a profile — see [system images](system-images.md) | `list`, `use`, `check`, `build`, `flash`, `deploy`, `size`, `diff` |
| `release` | Build a release profile into a merged flash `.bin`, an ESP Web Tools `manifest.json` and a `.dap` catalogue — see [releasing](../release.md) | `--profile` (required), `--out`, `--tag` |
| `img <verb>` | Image asset utilities | `convert <in> <out>`, `splash <out>` |

### `shell` subcommands

`dbt shell` types into the board's serial shell (115200 baud, never the 1200/2400
touch rates) and is meant for scripts and headless runs: the owner and CI-less
agents test a board with dbt alone.

| Verb | What it does |
| --- | --- |
| `shell run "<cmd>"` | Waits for a prompt, sends `<cmd>; echo <sentinel>:$?`, prints the command's output on stdout (no prompt, echo, sentinel or `\r`), reports the board's status as `[exit N]` on stderr and exits with it |
| `shell wait` | Blocks until the shell prompt answers (`--timeout`, default 60 s); follows the board across a re-enumeration |
| `shell klog` | Prints the kernel log, the board's `dmesg -x` (`dmesg` or `klog` on an older image); `--previous` prints the log of the boot before, when the board kept it; `--this-boot` leaves out the previous boot's lines, which only an older image prints; `--out FILE` writes it instead |
| `shell script FILE` | Runs a checked-in test script ([script format](testing.md#board-test-scripts)); `--check` validates it with no port, `--log FILE` keeps the transcript, `--fail-fast` stops at the first failed step |

The end of a command's output is found through a sentinel with a value unique to
each invocation, never the prompt, which a command's output can imitate; the echo
of the typed line and a status line printed by the command itself are ignored.
The whole typed line, sentinel included, must fit the shell's 255-byte line limit,
so a command is at most 231 bytes and must be one line.

Exit codes:

| Code | Meaning |
| --- | --- |
| `0`..`123` | The board's status, when it is in that range |
| `1` | The board's status is outside `0..123` (negative or 124 and up); the real value is printed in `[exit N]` |
| `124` | The command timed out (dbt sent one Ctrl-C and printed the output so far), or no shell prompt answered (`--prompt-timeout`, default 60 s) |
| `125` | A dbt-side error: no port, port lost, two boards and no selector, a command over the line limit or with a newline (refused before any port is opened), or a command that left an unterminated multi-line block (dbt sent Ctrl-C) |

`--interrupt-after S` sends Ctrl-C after S seconds and reports the status the
shell gives next. One `dbt shell` session per board: a second one on the same port
exits 125, because two readers on one tty steal alternating bytes.

#### Choosing the board

`shell` and `reboot` take `--port <device>` or `--usb <path>`, never both.
Every DuneOS board reports the same USB serial number, so with two boards attached
the USB port they are plugged into (`3-2`, `3-4`: the part of the `/sys/bus/usb`
name before the interface) is the only stable selector, and it survives the new tty
name a reboot gives. Without either option the usual resolution applies
(`.duneos_port`, `DUNEOS_PORT`, auto-detection), and two attached DuneOS boards are
refused with a message naming `--usb <path>` for each. `dbt reboot --wait-prompt`
returns only once the shell prompt answers on the re-enumerated port (exit 124 when
it does not).

#### Deploy checks the board

App build directories are shared by every board, so `app.elf` alone does not say
which board it was built for. `dbt build` records the board in `build/app.board`,
bound to the digest of that `app.elf`; a build that fails after relinking leaves a
record that no longer matches. `dbt system deploy`, `dbt deploy` and the sysbin
staging (`system build`, `system flash --no-build`) refuse an `app.elf` that is not
recorded for the target board, or has no record (built before the record existed),
before writing anything, and name the apps, the board each was built for and the
command that rebuilds them. `dbt release` builds per board and is unchanged.

### `system` subcommands

The `dbt system` family manages a reproducible build of the flash `sysbin`
LittleFS image, described by a **profile** under `profiles/`:

| Subcommand | Purpose |
| --- | --- |
| `system list` | List profiles in `profiles/` (active one marked with `*`) |
| `system use <name>` | Set the active profile (writes `.duneos_profile`, aligns `.duneos_board`) |
| `system check` | Validate the profile against the board + app permissions |
| `system build` | Build every app declared in the profile |
| `system flash` | Rebuild the profile's apps, stage `apps_flash` + `init_flash`, flash the `sysbin` partition |
| `system deploy [sd]` | Deploy the profile's `apps_sd` onto an SD card (`--to`, `--mtp`, `--serial [port]`, `--port`, `--baud`, `--force`; see [deploying](../../user/deploying.md)) |
| `system size` | Report kernel + sysbin + SD size projections vs partition limits |
| `system diff <other>` | Compare the active profile against another profile |

Most take `--profile <name>` to override the active profile; `system flash` also
accepts `--port`, `--baud` and `--no-build`. Full detail is on the
[system images & profiles](system-images.md) page.

### `img` subcommands

| Subcommand | Purpose | Key flags |
| --- | --- | --- |
| `img convert <in> <out>` | Convert a PNG/JPEG to DuneOS `.dr` (RGB565) format | `--resize WxH`, `--background R,G,B`, `--alpha keep` (write a `.dr` with an alpha plane) |
| `img splash <out>` | Render the procedural DuneOS splash art (output format follows the extension) | `--size WxH`, `--scale N`, `--also-dr` |

## The `setup` wizard

`python tools/dbt.py setup` is an interactive three-step wizard:

1. **Board** — lists every `boards/*/board.yaml` with its CPU, flash and PSRAM,
   and writes your choice to `.duneos_board`.
2. **Port** — lists detected serial ports (via `pyserial`) or lets you type a
   path, and writes it to `.duneos_port`.
3. **ESP-IDF** — locates an ESP-IDF **v6.1.x** install (checking `.duneos_idf`,
   `IDF_PATH`, then the usual install locations), saves the
   root to `.duneos_idf`, and runs `bspgen` for the chosen board. If no v6.1.x
   install is found it names the versions it did see and prints the exact
   clone/install commands rather than guessing.

DuneOS builds with **ESP-IDF v6.1.1**; the wizard verifies the major.minor and refuses
other versions (6.0 and 6.2 included), saying which version it found.

No `export.sh` needs to be sourced. For a git clone (`install.sh` run, tools in
`IDF_TOOLS_PATH`, `~/.espressif-<x.y.z>` next to a second tree, or `~/.espressif`) dbt asks `idf_tools.py` for the
environment; for the installer layout (`<base>/v6.1.1/esp-idf`) it runs that version's own
`activate_idf_v6.1.1.sh` and never another version's. Nothing outside the repository is
written. A `build-<board>/` directory configured by another ESP-IDF stops the build with the
directory to remove. Flashing a kernel always passes `--all` to `idf.py flash`, so a build
directory shared by several boards never skips a region.

The companion firmware is the one exception: `dbt companion build` needs the ESP-IDF its
`recipe.yaml` names (v6.0.1 today) and looks for exactly that tree, `IDF_PATH` first.

## Deleted-verb migration errors

Two verbs that used to exist were removed because they staged *every* built app
instead of the active profile's, overflowing the `sysbin` partition.
Rather than argparse's unhelpful "invalid choice", `dbt` recognises them by name
and tells you what to type instead:

| Removed | Use instead |
| --- | --- |
| `dbt flash sysbin` | `dbt system flash` |
| `dbt flashimg` | `dbt system flash` |

Pick the profile first with `dbt system use <name>` (or pass `--profile`).
Recovery images are profiles too: `dbt system flash --profile <board>-recovery`.

## Serial SD target

`tools/dbt/sdtarget.py` picks the card's route. A board with USB file transfer tries MTP first
(ADR 052). A board that declares neither `usb.mtp` nor `usb.msc` and has `console: uart`
(`serialtarget.serial_capable`) goes, in this order, to an explicit path, a mounted card,
`.duneos_sd`, then the serial target, and is never sent to an MTP device. `--serial [PORT]`
forces the serial target on any board, as does `--baud N` alone; `--port` / `--baud` set the
port and the rate (default 460800).

`tools/dbt/serialtarget.py` reuses the `dbt shell` session and its port lock. It reads
`/board.info` and refuses another board, refuses a board with no card mounted, then sends every
file the manifest does not vouch for in one `rb` session (`tools/dbt/xymodem.py` is the YMODEM
sender). Only files `rb` reported received are checked or removed; a file it never received is left as it was, and the file that stopped a batch is sent last in the retry (after `rm -f <name>.part` for it). The typed line chains with `&&`, so a failed `cd /sd` never runs `rb -y` elsewhere. The line returns to 115200 when `rb` ends; when nothing answers at the fast rate the
board is cancelled there and the transfer is asked again at 115200. Each file is compared with
the board's `sha256sum`, a mismatch is removed and sent once more, and dbt never lists a folder
of the card. The `icons.pack` files are sent, the single images they hold are not.
