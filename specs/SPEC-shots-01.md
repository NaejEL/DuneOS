# SPEC — SHOTS-01: real screen captures from the boards

Status: APPROVED
Blocking questions: none
Files scope: apps/system/bin/shot/**, kernel/duneos_kernel/src/drivers/display/drv_shot.c, kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.c, kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.h, kernel/duneos_kernel/include/duneos/shot*.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/fs_perm.c, sdk/display/libdisp.c, sdk/display/include/duneos/disp.h, tests/host/test_fs_perm.c, tests/host/test_shot*.c, tests/host/test_libdisp*.c, tests/host/Makefile, tools/dbt/cli.py, tools/dbt/screenshot.py, tools/dbt/sdtarget.py, tools/dbt/tests/test_screenshot*.py, tools/dbt/tests/test_sdtarget*.py, profiles/cardputer-default/profile.yaml, profiles/t-embed-default/profile.yaml, profiles/cardputer-release/profile.yaml, profiles/t-embed-release/profile.yaml, profiles/cardputer-full/profile.yaml, tools/dbt/tests/test_full_profiles_ship_every_bin.py, tests/host/.gitignore, docs/dev/screenshots.md, docs/user/running-apps.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/061-screen-capture.md, docs/adr/README.md, docs/assets/screenshots/*, mkdocs.yml, ROADMAP.md, CHANGELOG.md
Depends on: GFX-AUTO-01 (merged, `bc42e223`), SD-BUSY-01 (MTP default transfer), SHELL-BG-01 (`run -b`)
Priority: 2
Delivered when: orchestrator board run passes on CardPuter and T-Embed — `dbt screenshot --app X` yields a correct PNG for launcher, settings, snake, radar, files, g_shell, tetris on each board where the app runs (`files`, `permissions: 805`, has no FS_WRITE: its capture proves the permission path), no stack-overflow report and no watchdog reset while armed; then `docs/assets/screenshots/app-*.png` are replaced by the real captures (may be a follow-up commit). Never run by the build cycle (LEG-37).
Verified: factory-run-20261216-132530

## Context

- `docs/assets/screenshots/app-*.png` are mockups (commit `dc4ec6e9`).
- **T-Embed (PSRAM).** `/dev/fb0` (`drv_fb_st7789.c`) keeps a full RGB565 back-buffer in PSRAM (`s_fb`). It has `write` and `ioctl` but **no `read`**. `gfx_open_mode()` (`sdk/display/gfx.c:129`) picks fb0 in every mode, so every libgfx app on that board draws into `s_fb`, STREAM apps included.
- **CardPuter (no PSRAM).** No fb0. Every libgfx pixel reaches the panel through `disp_write_area()` (`sdk/display/libdisp.c:32`) — STREAM, BANDED, `gfx_canvas_present`, BUFFERED.
- **RAMRD read-back is impossible on the CardPuter**: the display SPI has no MISO (`boards/m5stack-cardputer/board.yaml:88`).
- **Retained CardPuter design: mirror panel writes into an SD file.** While a capture is armed, `disp_write_area()` also sends each area to a new kernel node `/dev/shot0`; the kernel writes the rows at their offset into a mirror file on the SD, used as a framebuffer. RAM cost: a few bytes of state, no pixel buffer. Limit: only what is drawn after `shot arm` is captured.
- **Why a kernel node, not app-side file writes**: app-side writes would need FS_WRITE in every drawing app (ADR 046) and `files` lacks it. A `/dev` node gated on the FB bit fits ADR 047; every display app already declares FB.
- **Pixel order**: at both capture points pixels are logical (already rotated by MADCTL), little-endian RGB565. The swap to panel order (`st7789_swap565`) happens later.
- **Existing blocks**: serial `board_reset.shell_command()` + `serial_ports.resolve()`; MTP pull `LibmtpBackend.read_file(handle)` (`mtp_libmtp.py:177`) behind `sdtarget.MtpTarget`; Pillow in the venv (`tools/dbt.py:33`); FAT LFN enabled (`sdkconfig.defaults:37`).

### Capture file format (normative)

Little-endian, 16-byte header, then `width*height*2` pixel bytes, rows top to bottom. File size is exactly `16 + width*height*2`.

| Off | Type | Field |
| --- | --- | --- |
| 0 | 4 B | magic `"DSHT"` |
| 4 | u8 | version = 1 |
| 5 | u8 | pixel format: 1 = RGB565 |
| 6 | u8 | byte order: 0 = little-endian, 1 = big-endian (panel order) |
| 7 | u8 | rotation: quarter turns clockwise to apply when converting (0..3) |
| 8 | u16 | width |
| 10 | u16 | height |
| 12 | u16 | flags: bit0 = mirror capture (pixels not drawn since `shot arm` are 0) |
| 14 | u16 | reserved = 0 |

The device writes byte order 0, rotation 0. Files: `/sd/shots/<stem>-<n>.shot`, `<n>` = smallest unused integer ≥ 1.

## Scope

1. **Kernel node `/dev/shot0`**, registered with `DUNEOS_DRIVER_REGISTER` when the board has SD and a display (no Kconfig, `drv_sdctl` precedent). Ioctls and header in `kernel/duneos_kernel/include/duneos/shot*.h`.
   - **arm**: no-op on fb0 boards; elsewhere creates or zero-fills `/sd/shots/.mirror`.
   - **area write** (x, y, w, h + pixels): effective only while armed.
   - **take(stem)**: writes the next numbered file, returns its path. fb0 boards copy `s_fb` through a kernel accessor; elsewhere copy the mirror (arming stays on).
   - **off**: disarm, remove the mirror.
   - Kernel writes only under `/sd/shots/`, names it generates. Stem must match `[A-Za-z0-9_-]{1,24}`, else `-EINVAL`. ADR 001 errors.
2. **`fs_perm.c`**: a `numbered(node, len, "shot")` row → `DUNEOS_PERM_FB`; `shot0` in `test_dev_nodes`; a row in ADR 047's table.
3. **libdisp**: opens `/dev/shot0` once at `disp_open`; open failure → app runs exactly as today. While armed each `disp_write_area` is mirrored. No change to `abi.h`/`symbols.c`.
4. **`shot` bin** (`apps/system/bin/shot/`): `shot arm`, `shot [stem]` (default `screen`), `shot off`. Exactly one output line: `shot: wrote <path>` or `shot: error: <reason>`. `permissions: 544` (FB | FS_READ). Shipped in `apps_sd` of `cardputer-default` and `t-embed-default`.
5. **`dbt screenshot`** (`tools/dbt/screenshot.py`, wired in `cli.py`): `[--app NAME] [--out PNG] [--scale 1|2] [--crop X,Y,W,H] [--delay S] [--port P] [--to DIR | --mtp SEL] [--from FILE]`.
   - Online: `shot arm`, then `run -b NAME` + `--delay` (default 3 s) when `--app`, then `shot <NAME|screen>`; wait for the `shot:` line (15 s timeout); pull via `sdtarget` (new `get_file(rel) -> bytes` on DirTarget and MtpTarget); convert.
   - `--from FILE` converts a local file, no board.
   - Pure Python (`zlib` + `struct`): 5-bit → `(v<<3)|(v>>2)`, 6-bit → `(v<<2)|(v>>4)`; rotation from header, then crop (logical coords), then nearest-neighbour scale. No device frame.
6. **Docs**: `docs/dev/screenshots.md` (in `mkdocs.yml` nav); one mention in `docs/user/running-apps.md`; `docs/adr/061-screen-capture.md` (kernel writes on behalf of an FB holder) + index entry in `docs/adr/README.md`; one `CHANGELOG.md` entry; one `ROADMAP.md` line.

## Acceptance criteria

- [ ] AC1 — `tools/dbt/tests/test_screenshot.py` builds files in `tmp_path`: a valid header parses to (w, h, byte order, rotation, flags); bad magic, version ≠ 1, pixel format ≠ 1, rotation > 3, size ≠ `16+w*h*2` each raise an error naming the defect.
- [ ] AC2 — Known pixels in both byte orders: `0xF800` → (255,0,0); `0x07E0` → (0,255,0); `0x001F` → (0,0,255); `0x8410` → (132,130,132). Bytes `00 F8` order 0 and `F8 00` order 1 both give red.
- [ ] AC3 — A 3×2 image with distinct pixels at rotation 0..3 gives 3×2, 2×3, 3×2, 2×3, each corner at its expected position.
- [ ] AC4 — `--scale 2` doubles both dimensions (nearest neighbour); `--crop` keeps exactly the requested pixels; a crop outside the image exits non-zero with a message.
- [ ] AC5 — Valid PNG: signature, IHDR (8-bit RGB), correct CRCs, IDAT inflates to the expected rows. A test reading `tools/dbt/screenshot.py` from the git index finds no `PIL` import.
- [ ] AC6 — `dbt.cli.main(["screenshot", "--from", f, "--out", p])` (`PYTHONPATH=tools`) returns 0 and writes `p`; corrupt `f` → non-zero, no `p`. No test runs `tools/dbt.py` as a subprocess.
- [ ] AC7 — Online CLI with injected seams (fake serial, fake target): commands sent in order `shot arm`, `run -b snake`, `shot snake`; command echo ignored; `shot: wrote /sd/shots/snake-1.shot` triggers `get_file("shots/snake-1.shot")`; `shot: error: …` or timeout → non-zero with the reason.
- [ ] AC8 — `get_file` returns the bytes from a DirTarget in `tmp_path` and from an MtpTarget on a fake backend; a missing file raises an explicit error.
- [ ] AC9 — A pytest test reads `kernel/duneos_kernel/include/duneos/shot*.h` from the git index and checks magic `DSHT`, version 1 and a `_Static_assert` on a 16-byte header match the Python constants.
- [ ] AC10 — `make -C tests/host test` passes and includes a new `test_shot*` covering: exact encoded header bytes; stem validation (`launcher`, `g_shell` accepted; `../x`, empty, 25 chars refused); next `<n>` from a list of existing names; row offset `16 + (y*W + x)*2`.
- [ ] AC11 — `tests/host/test_libdisp*` with stubbed `open`/`ioctl`/`write`/chip ops: `/dev/shot0` refused → zero mirror calls and chip `write_area` still called; not armed → nothing written to the node; armed → one area write of `w*h*2` pixel bytes per `disp_write_area`.
- [ ] AC12 — `test_fs_perm` asserts `shot0` requires `DUNEOS_PERM_FB`; `tools/dbt/tests/test_devfs_rows.py` passes; ADR 047's table has a `shot` row.
- [ ] AC13 — `apps/system/bin/shot/duneos.yaml` has `permissions: 544`; `test_bin_args_need_fs_read.py` passes; `python3 tools/dbt.py buildall` passes, symbol check included.
- [ ] AC14 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer` and `lilygo-t-embed-cc1101`. `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h kernel/duneos_kernel/src/symbols.c` is empty.
- [ ] AC15 — No pixel buffer in the kernel: `drv_shot.c` has no `malloc`/`osal_mem_alloc`; `.bss + .data` of its object ≤ 1024 B (`xtensa-esp32s3-elf-size` in `build-m5stack-cardputer/`).
- [ ] AC16 — Docs: `docs/dev/screenshots.md` exists, in `mkdocs.yml` nav, describes the format, the arm-then-launch limit on the CardPuter and `dbt screenshot`; `docs/user/running-apps.md` mentions `shot`; `CHANGELOG.md` mentions `dbt screenshot`; `ROADMAP.md` has one SHOTS-01 line and stays under its size cap (existing test); `docs/adr/061-screen-capture.md` exists.
- [ ] AC17 — `python3 tools/dbt.py test` passes, run **after** committing (tests read the git index). Delivered as new commits, never amended.

## Out of scope

bspgen-generated files and any `board.yaml`; `DUNEOS_ABI_VERSION`, `symbols.c`, libgfx drawing modes (`gfx.c` unchanged), libst7789; RAMRD read-back; key chord (Q1); auto-stop of the current UI app (Q2); `.github/workflows/ci.yml`; replacing the PNGs (board run, orchestrator).

## Risks

- **Stack (LEG-37)**: while armed, the FAT/SD write path runs on the drawing app's task stack. Board run only; `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` names an overflow.
- **fd lifetime**: the kernel's mirror file must outlive the `shot arm` process. Fds left open by an app are closed when its run ends (SHELL-02) — the kernel must not open it through tracked app wrappers.
- **Permission exception**: the kernel creates SD files for an FB holder without FS_WRITE. Guard: `/sd/shots/` confinement + generated names; ADR 061 records it.
- **Frame rate**: one SD write per area while armed (one per pixel for `gfx_pixel` in STREAM). Not measured by tests.
- **Two display apps on the CardPuter**: if g_shell keeps drawing alongside `run -b X`, the mirror records the mix.
- **Busy SD**: in `usb.msc` mode writes return `EIO`; the bin prints `shot: error: …` and does not hang.
- **Torn capture** on fb0: accepted.
- **magic-literals gate** scans `kernel/`: no hardware constant in the driver.

## Open questions

- Q1 — Key chord to trigger a capture: (a) this delivery, (b) follow-up.
  Default: (b). The shell trigger serves `dbt screenshot`; a chord touches the input path, outside this scope.
  Answer: (b). The shell trigger serves `dbt screenshot`; a chord touches the input path, outside this scope. (default applied automatically)
- Q2 — With `--app`, stop the current UI app first, or kill the captured app afterwards?
  Default: neither. `docs/dev/screenshots.md` gives the procedure (`stop g_shell` on the CardPuter).
  Answer: neither. `docs/dev/screenshots.md` gives the procedure (`stop g_shell` on the CardPuter). (default applied automatically)
- Q3 — Ship `shot` in `apps_flash` or `apps_sd`?
  Default: `apps_sd` of `cardputer-default` and `t-embed-default` (flash minimal, ASSETS-01; dev tool).
  Answer: `apps_sd` of `cardputer-default` and `t-embed-default` (flash minimal, ASSETS-01; dev tool). (default applied automatically)
  Amendment (orchestrator, iteration 1): the release profiles have no SD part and `test_release_profiles.py` requires every `apps/system/bin` command in their `apps_flash`, so `shot` is also added to `apps_flash` of `t-embed-release`. Not `cardputer-release`: with it the sysbin image has 24 free blocks, below the 26-block margin (`dbt system size`); `test_release_profiles.py` exempts it there. The built host test binaries `test_shot`/`test_libdisp` go in `tests/host/.gitignore`.
  Amendment (owner, 2026-12-16): a `*-full` profile ships every system command. `shot` is in `apps_sd` of `cardputer-full` (in flash it leaves 24 free blocks, below the margin), and `test_full_profiles_ship_every_bin.py` enforces it for every `-full` profile.
- Q4 — Dedicated ADR or ADR 047 addendum only?
  Default: new ADR 061 + one row in ADR 047's table.
  Answer: new ADR 061 + one row in ADR 047's table. (default applied automatically)
- Q5 — Default `--out`?
  Default: `./<stem>-<n>.png` in the current directory.
  Answer: `./<stem>-<n>.png` in the current directory. (default applied automatically)
- Q6 — Pillow or pure Python for the PNG?
  Default: pure Python (`zlib` + `struct`).
  Answer: pure Python (`zlib` + `struct`). (default applied automatically)
- Q7 — Arming persists across reboot?
  Default: no (RAM state); a stale `/sd/shots/.mirror` is overwritten at the next arm.
  Answer: no (RAM state); a stale `/sd/shots/.mirror` is overwritten at the next arm. (default applied automatically)
