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
| `.duneos_idf` | `dbt setup` | the ESP-IDF v6.0.x root, when auto-detection needs a hint |
| `.duneos_sd` | hand-edited | the SD card mount point |

`.duneos_board` drives the whole build — see [Adding a board](../adding-a-board.md).

## Verb reference

| Verb | Purpose | Key flags / arguments |
| --- | --- | --- |
| *(none)* | Launch the full-screen TUI | — |
| `setup` | Interactive wizard: board → port → ESP-IDF, then runs bspgen | — |
| `bspgen [board]` | Generate the BSP files (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`) | `--all`, `--list`, `--dry-run` |
| `flash kernel` | Build + flash the kernel (wraps `idf.py`) in `build-<board>/`, one directory and `sdkconfig` per board | `--build-only`, `--flash-only`, `--monitor` |
| `reboot` | Reboot a running DuneOS board over USB: shell command, then the 1200/2400-baud touch ([build and flash](../build-and-flash.md#native-usb-recovery-touch)) | `--download`, `--port` |
| `flash sd [path]` | Build every app and deploy to an SD card | `--to`, `--mtp [bus:devnum or serial]`, `--force` |
| `new <name>` | Scaffold a new app (`.c` + `duneos.yaml`) from a template | *(positional)* `name` |
| `build` | Build the app in the current directory → `<app>.dap` | — |
| `info` | Show the built ELF's manifest, memory footprint, undefined symbols and relocations | — |
| `deploy [path]` | Copy the built app to an SD card | `--elf`, `--bin`, `--to`, `--mtp`, `--force` |
| `clean` | Remove the current app's build artefacts | — |
| `buildall [path]` | Build every app under `apps/system` + `apps/user` (deploy if `path`, `--to` or `--mtp` is given) | `--clean`, `--to`, `--mtp`, `--force` |
| `cleanall` | Remove build artefacts for all apps | — |
| `qemu` | Boot the image under QEMU and assert the boot + `.dap` load sequence | `--board`, `--build-dir`, `--timeout`, `--no-build`, `--payload`, `--quiet`, `--gdb-port`, `--no-gdb-diag` |
| `test` | Run the pre-PR gates the machine can run | `--fuzz`, `--qemu`, `--allow-missing` |
| `posix` | Regenerate the POSIX conformance page ([POSIX conformance](../posix-conformance.md)) from `symbols.c`, libdune and the recorded header probe | `--check` (stale page exits non-zero), `--probe` (rebuild the probe record, needs `xtensa-esp32s3-elf-gcc`), `--out` |
| `port-inventory` | Print `path:line:kind` for every ESP-IDF/FreeRTOS/Xtensa touchpoint; `--check` fails when the committed inventory (`project/port-inventory.md`) disagrees with the scan | `--check` |
| `system <verb>` | Compose, validate and flash an image from a profile — see [system images](system-images.md) | `list`, `use`, `check`, `build`, `flash`, `deploy`, `size`, `diff` |
| `release` | Build a release profile into a merged flash `.bin`, an ESP Web Tools `manifest.json` and a `.dap` catalogue — see [releasing](../release.md) | `--profile` (required), `--out`, `--tag` |
| `img <verb>` | Image asset utilities | `convert <in> <out>`, `splash <out>` |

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
| `system deploy [sd]` | Deploy the profile's `apps_sd` onto an SD card (`--to`, `--mtp`, `--force`; see [deploying](../../user/deploying.md)) |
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
3. **ESP-IDF** — locates an ESP-IDF **v6.0.x** install (checking `.duneos_idf`,
   `IDF_PATH`, `idf.py` on `PATH`, then the usual install locations), saves the
   root to `.duneos_idf`, and runs `bspgen` for the chosen board. If no v6.0.x
   install is found it prints the exact clone/install commands rather than
   guessing.

DuneOS pins **ESP-IDF v6.0.1**; the wizard verifies the major.minor and refuses
other versions.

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
