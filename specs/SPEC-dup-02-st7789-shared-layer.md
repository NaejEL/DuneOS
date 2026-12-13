Status: DELIVERED
Blocking questions: none
Files scope: lib/st7789/*, lib/st7789/include/duneos/*, kernel/duneos_kernel/src/drivers/display/st7789_hw.c, kernel/duneos_kernel/src/drivers/display/st7789_hw.h, kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.c, kernel/duneos_kernel/CMakeLists.txt, sdk/display/libst7789.c, sdk/display/include/duneos/st7789.h, tools/dbt/capabilities.py, tools/dbt/builder.py, tools/dbt/magic.py, tools/dbt/tests/test_one_st7789_layer.py, tools/dbt/tests/test_capabilities_display.py, tests/host/Makefile, tests/host/.gitignore, tests/host/test_st7789_seq.c, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, docs/adr/043-shared-pure-units.md, docs/dev/adding-a-driver.md, docs/dev/sdk/graphics.md, docs/dev/the-sdk.md, ROADMAP.md, .duneos_board, .duneos_idf, .duneos_port
Depends on: SPEC-pwr-01-screen-off-idle
Priority: 3

# SPEC — DUP-02: one ST7789 command layer shared by the kernel fb driver and libst7789


## Context

ROADMAP.md row DUP-02 (duplication table, line 651): `kernel/.../display/st7789_hw.c` ↔ `sdk/display/libst7789.c`. Both files duplicate the ST7789 init, the windowing and the RGB565 byte-swap. The row records that the two copies diverged on init order and on `RAMCTRL`. Each copy runs on one board only.

- **T-Embed** (`boards/lilygo-t-embed-cc1101/board.yaml`, `psram_size_mb: 8`). bspgen emits `CONFIG_DUNEOS_DRV_FB=y` (`tools/duneos-bspgen.py:1171`), so the kernel compiles `st7789_hw.c` + `drv_fb_st7789.c` (`kernel/duneos_kernel/CMakeLists.txt:193-195`). Panel: 320×170, `rotation: 3`, `madctl: 0xA0` (MY|MV, so SWAP_XY=1), `col_offset: 35`, `row_offset: 0`, `rst_pin: -1`, BL on GPIO 21. The board.yaml comment says this was verified on hardware on 2026-11-12.
- **CardPuter** (`boards/m5stack-cardputer/board.yaml:127-139`, `psram_size_mb: 0`). There is no kernel display driver. Apps link `sdk/display/libst7789.c` through the `display` capability (`tools/dbt/capabilities.py:143-156`, `{sdk}/display/lib{driver}.c`) and drive the panel over `/dev/spi-1` + `/dev/gpiochip0`. Panel: 240×135, `rotation: 1`, which gives MADCTL 0x60 from the bspgen table at `duneos-bspgen.py:608-612` (SWAP_XY=1), `col_offset: 53`, `row_offset: 40`, RST 33, BL 38.
- ADR 043 (`docs/adr/043-shared-pure-units.md`) already sets the pattern for this dedup. A unit shared by kernel and userspace lives under `lib/<name>/` and may use only C17 + libc. Its I/O is injected, it does no logging, and it returns `int` 0 / -errno. Its header lives at `lib/<name>/include/duneos/`. Each side compiles it in place: the kernel through CMake `SRCS`, apps through the `$ROOT/` source prefix of `dbt` (`tools/dbt/builder.py:109-135`). It is host-tested in `tests/host` against the shipped source. `lib/elf/` is the only existing unit. ADR 043 also adds a rule: **a dedup must not drop a check either side had.**

### How the two copies diverge today (measured on `main` @ 632a2a9)

| Aspect | `st7789_hw.c` (T-Embed) | `libst7789.c` (CardPuter) |
| --- | --- | --- |
| Command defines | includes `RAMCTRL 0xB0` | no `RAMCTRL` |
| Init after SWRESET(120 ms) and SLPOUT(120 ms) | `MADCTL`, then `COLMOD 0x55`, then `RAMCTRL {0x00,0xF0}` | `COLMOD 0x55`, then `MADCTL`, with no `RAMCTRL` |
| Rest of init | `INVON`, `NORON` (10 ms), `DISPON` (10 ms): identical | identical |
| HW reset | RST low 10 ms / high 120 ms when the pin is ≥0: identical | identical |
| Backlight | not driven before init; set high **before** the clear-to-black | driven **low** at open; set high **after** the clear-to-black |
| Clear | `st7789_hw_clear(color_be)`, a static `s_clear_line[320]`, with no width guard | stack `row[320]`; skipped when `width > 320`; black only |
| Window (CASET/RASET/RAMWR) | the same arithmetic, picked at compile time from `DUNEOS_DISPLAY_SWAP_XY` (ROW_OFFSET goes to CASET when SWAP_XY) | the same arithmetic, picked at runtime from `c->swap_xy` |
| RGB565 swap | done in `drv_fb_st7789.c:57` per pixel into `s_chunk` | done in `libst7789.c` `write_area` per pixel into stack `line[320]` |
| Data transfer | one `spi_device_transmit` per data call | DC set by a gpiochip ioctl, then `write()` in chunks of ≤2048 bytes |

The `RAMCTRL {0x00,0xF0}` the kernel sends is the comment's "big-endian default". In the ST7789V datasheet these two parameter bytes are the register's reset values, and SWRESET already restores those. MADCTL and COLMOD are independent registers, so the order in which they are written does not change the final register state. Both claims have to be checked against the datasheet (see AC2). If they hold, the T-Embed's sequence is a valid superset for both boards.

`specs/SPEC-pwr-01-screen-off-idle.md` adds `SLPIN` (0x10) and the SLPOUT wake path to `st7789_hw.c` (T-Embed only). The CardPuter stays backlight-only (PWR-01 Q1 default). Its Files scope includes `kernel/duneos_kernel/src/drivers/display/*`, so DUP-02 is built on top of the merged PWR-01.

## Scope

1. A new shared pure unit under `lib/st7789/`, following ADR 043. It is the single definition of:
   - the ST7789 command bytes;
   - the init sequence (commands, parameter bytes and the delays between them);
   - the window computation (x, y, w, h, col/row offsets, swap_xy) as the CASET/RASET/RAMWR byte sequence;
   - the RGB565 host-to-wire byte-swap of a pixel run;
   - the SLPIN/SLPOUT commands brought in by PWR-01.

   The unit sends its output through a caller-supplied transport callback that separates command bytes from data bytes. It does no GPIO, SPI, sleep or logging of its own, so delays are handed to the caller.
2. `st7789_hw.c` (+ `drv_fb_st7789.c` for the swap) and `libst7789.c` both use that unit and stop carrying their own copies of the above. Their transport, GPIO, reset, backlight and buffer code stays on each side.
3. One init sequence is chosen for both boards (Q1). Each board's visible output must not change.
4. Wiring:
   - The kernel compiles the unit in place under `CONFIG_DUNEOS_DRV_FB`.
   - The `display` capability with `driver: st7789` pulls the unit into every app that links `libst7789.c`, together with the unit's include directory.
5. Host tests on the pure layer, plus pytest gates. These follow LEG-38 (no gitignored file is read) and the "no own-CLI" lesson (`tools/dbt.py` is never invoked).
6. Docs and ROADMAP updated in the same change.

## Acceptance criteria

- [ ] **AC1 — Unit exists and is pure.** `lib/st7789/` holds one `.c` file and its public header under `lib/st7789/include/duneos/`. Neither file includes a header outside libc / `<stdint.h>`/`<stddef.h>`/`<stdbool.h>` and `duneos/` headers of the same unit. That means no `esp_*`, `driver/*`, `freertos/*`, `board_config.h`, `duneos/board.h`, `libdune`, `fcntl.h` or `unistd.h`. Verified by `tools/dbt/tests/test_one_st7789_layer.py`, which reads the git index (`git ls-files -s` + `cat-file`). Public functions that can fail return `int` 0 / -errno (ADR 001).
- [ ] **AC2 — Divergence documented and the sequence decided.** The divergence table above, kept current against the final code, appears in either `docs/adr/043-shared-pure-units.md` (new Consequences entry for `lib/st7789/`) or `docs/dev/adding-a-driver.md`. It also states:
  - the sequence retained (Q1);
  - the datasheet basis (ST7789V document and section or table for RAMCTRL 0xB0 reset values and for MADCTL/COLMOD independence);
  - which board each former sequence served and showed correctly.
- [ ] **AC3 — One definition.** `test_one_st7789_layer.py` fails if any tracked `.c`/`.h` outside `lib/st7789/` and `tests/host/` defines an ST7789 command byte macro (`#define ST7789_<NAME> 0x..` for SWRESET, SLPIN, SLPOUT, NORON, INVON, DISPON, CASET, RASET, RAMWR, MADCTL, COLMOD, RAMCTRL). It also fails if the set of tracked files calling the unit's public init-sequence and window functions differs from exactly `{kernel/duneos_kernel/src/drivers/display/st7789_hw.c, sdk/display/libst7789.c}`. The test builds the search patterns from pieces so the test file itself is not a hit, following `test_one_elf_reader.py`.
- [ ] **AC4 — Host test of the init sequence.** `tests/host/test_st7789_seq.c` is added to `TESTS` in `tests/host/Makefile`. Its binary is listed in `tests/host/.gitignore`. It compiles the shipped `lib/st7789/*.c` under the Makefile's `-Wall -Wextra -Werror`. Using a recording transport, it asserts the exact ordered stream of (command | data | delay) items the init emits for MADCTL 0x60 (CardPuter) and for 0xA0 (T-Embed): every command byte, every parameter byte (COLMOD 0x55, MADCTL value, and RAMCTRL 0x00 0xF0 if Q1 keeps it) and every delay value (120, 120, 10, 10 ms). `make -C tests/host` passes.
- [ ] **AC5 — Host test of the window for both geometries.** The same test asserts the exact CASET/RASET parameter bytes followed by RAMWR for at least these cases:
  - CardPuter (240×135, swap_xy=1, col 53, row 40), full screen (0,0,240,135): CASET `00 28 01 17`, RASET `00 35 00 BB`.
  - T-Embed (320×170, swap_xy=1, col 35, row 0), full screen (0,0,320,170): CASET `00 00 01 3F`, RASET `00 23 00 CC`.
  - One interior sub-rectangle per board, for example (10,5,20,8): CardPuter CASET `00 32 00 45` / RASET `00 3A 00 41`; T-Embed CASET `00 0A 00 1D` / RASET `00 28 00 2F`.
  - One swap_xy=0 case with non-zero offsets, so that both branches are covered.

  The expected values above are derived from today's arithmetic, which is identical on both sides. A Builder who finds a mismatch must stop and report it rather than adjust the expectation.
- [ ] **AC6 — Host test of the byte-swap.** The test asserts that the swap maps `0xF800` to `0x00F8` and `0x001F` to `0x1F00`, that it is an involution on a run of 0, 1 and 320 pixels, and that it writes nothing past the run's end (sentinel word).
- [ ] **AC7 — SLPIN/SLPOUT preserved.** The behaviour PWR-01 delivered on the T-Embed still compiles and references the shared command definitions: `objdump -d` of the T-Embed kernel ELF still shows the off path issuing SLPIN, as in PWR-01 AC5. PWR-01's host test (`tests/host/test_screen_idle`) still passes.
- [ ] **AC8 — Kernel build, T-Embed and CardPuter.** After `python tools/duneos-bspgen.py boards/<b>/board.yaml` and a full clean, `idf.py build` passes for `lilygo-t-embed-cc1101` and for `m5stack-cardputer`, with no new warning in the touched files. `xtensa-esp32s3-elf-nm` of the T-Embed ELF lists the unit's init and window symbols, so the code is not compiled out behind a `#if CONFIG_*`. The CardPuter ELF does not list them, because there is no kernel display there.
- [ ] **AC9 — App build.** `python tools/dbt.py buildall` passes for the CardPuter, with no new warning in `libst7789.c` or `lib/st7789/*.c`. `tools/dbt/tests/test_capabilities_display.py` calls `dbt.capabilities.resolve()` (imported via `PYTHONPATH=tools`, with the board dict built in the test, not read from `boards/*` generated files). It asserts that `display` with `driver: st7789` yields `sdk/display/libdisp.c`, `sdk/display/libst7789.c` and the `lib/st7789/` source, and that the unit's include directory reaches the compile line. That check goes through `builder.py`'s include derivation, as `test_builder_source_prefix.py` does for `lib/elf`.
- [ ] **AC10 — No regression in the Python suite.** `python -m pytest tools/dbt/tests -q` passes. No new test opens a gitignored path (enforced by the root `conftest.py`) or shells out to `tools/dbt.py`.
- [ ] **AC11 — ABI untouched.** `git diff` shows no change to `kernel/duneos_kernel/include/duneos/abi.h`, `symbols.c` or the API table. The unit is compiled into the kernel and into apps, never exported.
- [ ] **AC12 — Docs and ROADMAP.**
  - ADR 043 Consequences names `lib/st7789/` as the second shared unit and its two consumers.
  - `docs/dev/sdk/graphics.md` and `docs/dev/adding-a-driver.md` point to the shared layer where they describe the ST7789 path.
  - The comments in both `board.yaml` files that cite `st7789_hw.c:<line>` (T-Embed :80 and :101) are corrected to the new location. Only comments change in those files, so bspgen does not need to be re-run for them.
  - A `grep -rn "st7789_hw.c:[0-9]"` over tracked files returns no stale line reference.
  - The ROADMAP.md DUP-02 row's Status column reads "DELIVERED (host and build gates), board runs open" with a link to this spec, and is updated to delivered once the *Delivered when* run is recorded.

## Out of scope

- Any bspgen-generated file (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`), and any change to `board.yaml` beyond comment text. Panel geometry, offsets, MADCTL and rotation keep their current values.
- DUP-04 (bspgen ↔ boardgen MADCTL table duplication) and the ROADMAP follow-up about libst7789's 3 warnings on the T-Embed (line 993). Both are recorded and stay as they are, unless Q3 decides otherwise.
- Changing how each side transfers data: SPI driver, DC toggling, chunk size, DMA buffers, the fb lock, `/dev/spi-N` sharing (Phase 24.x CS conflict) and any spidev migration.
- Backlight policy and PWR-01's idle state machine. CardPuter SLPIN stays out of scope (PWR-01 Q1).
- `abi.h`, the export table, `libdune`, `gfx.c`/`libdisp.c` behaviour.
- Supporting another display controller, or making the unit generic beyond ST7789.

## Risks

- **Visible regression on one board.** Moving to one sequence means the CardPuter receives RAMCTRL and the MADCTL-before-COLMOD order for the first time (if Q1 keeps the default). If either datasheet claim in Context turns out to be wrong for the CardPuter's panel lot, colours or endianness change. Only the board run catches this (LEG-37), so the *Delivered when* run is required rather than waivable.
- **LEG-37 stack depth.** The kernel side runs `st7789_hw_init` from the driver-init path at boot. If that path runs on `main_task` (3584 B ESP-IDF default), it has little margin. Routing every command through a callback adds a frame, and possibly a recording buffer. On the app side, `write_area`/`open` already keep 640 B line buffers on the stack, and the shared swap must not add a second one. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` makes an overflow show itself, but only on the board.
- **Concurrency with PWR-01.** Both specs touch `st7789_hw.c`. DUP-02 must start from the merged PWR-01 or rebase onto it. The SLPIN/SLPOUT bytes and PWR-01's ≥120 ms SLPOUT rule move into the unit without changing timing.
- **Sending to libst7789's transport through a callback.** The CardPuter path toggles DC by ioctl and then calls `write()` as two syscalls. If the callback design merges or reorders command and data emissions, the DC/data pairing on the wire changes.
- **Capability resolution.** The `display` capability's `sources` only expand `{sdk}` today. Pulling a `$ROOT/lib/...` source in through a capability is new, and a mistake there breaks every display app's build on the CardPuter. On the T-Embed, libst7789 is also pulled in under its no-`DEV_INDEX` branch, so the unit gets compiled there too and must not add warnings.
- **Flash/RAM.** The kernel heap on the CardPuter is unaffected, because the kernel has no display there. Each display `.dap` grows by the unit's size and loads into the app's pool, so `.dap` size changes should be reported in the PR.

## Open questions

- Q1 — Which init sequence wins on both boards? (a) The T-Embed's: MADCTL, COLMOD 0x55, RAMCTRL {0x00,0xF0}, INVON, NORON, DISPON. (b) The CardPuter's: COLMOD, MADCTL, no RAMCTRL. (c) A per-board variant chosen by the caller.
  Default: (a). It is the sequence most recently fixed against hardware (T-Embed bring-up, matching ESP-IDF's own st7789 panel driver). Its extra RAMCTRL bytes are the datasheet reset values, and MADCTL/COLMOD order does not affect the final register state, so the CardPuter should look the same. The board run confirms it. If the CardPuter run shows any difference, fall back to (c) and record why.
  Answer: (a) the T-Embed sequence, fallback (c) if the CardPuter run shows a difference (owner 2026-12-13)
- Q2 — Should the shared unit also own the clear-to-black step and the backlight-on point? Today BL goes on before the clear on the T-Embed and after it on the CardPuter.
  Default: no. Clear and backlight involve GPIO and buffers, and ADR 043 keeps that I/O with the caller. Each side keeps its current BL ordering, and the clear only uses the shared window function. Behaviour stays exactly as it is.
  Answer: default.
- Q3 — Should the three T-Embed warnings in `libst7789.c`'s no-`DUNEOS_DISPLAY_DEV_INDEX` branch (ROADMAP line 993) be fixed in this change, since that file is being rewritten anyway?
  Default: yes, but only if the rewrite removes the unused helpers naturally (AC9's "no new warning" becomes "no warning"). Otherwise leave it to its own ROADMAP item.
  Answer: default.
- Q4 — Should the init delays live in the shared table (handed to the transport as delay items) or stay hard-coded on each side?
  Default: in the table. Both sides use identical timings today (120/120/10/10 ms), so a single definition is what removes the duplication, and AC4 can then check the delays.
  Answer: default.
- Q5 — Where does the divergence and decision record live: a new Consequences entry in ADR 043, or a new ADR?
  Default: a Consequences entry in ADR 043. DUP-02 applies an existing decision and does not take a new one, as DUP-01's record shows.
  Answer: default.

## Board run (post-merge)

Owner decision 2026-12-13: this spec merges on green CI; the board run below is done afterwards in a grouped hardware session and recorded in the spec's ROADMAP row, which stays "board run open" until then. It is **not** an acceptance criterion of the build cycle: the verifier does not wait for it and must not fail the cycle for its absence. Criteria above marked hardware or MANUAL are this same run: the verifier reports them as pending, never as failed.

- [ ] MANUAL (post-merge) — on both the M5Stack CardPuter and the LilyGO T-Embed CC1101, flashed from the merged tree (bspgen re-run, full clean between boards), `launcher`, `waves` and `gfx_demo` each render with correct colours (red is shown as red, not blue; white is white), no shifted or wrapped columns or rows at any edge, and the same orientation as before the change. The PR or ROADMAP records the result for each board, and the result is compared against a photo or written description taken before the change.
