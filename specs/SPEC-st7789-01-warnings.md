Status: DELIVERED
Blocking questions: none
Files scope: sdk/display/libst7789.c, specs/SPEC-st7789-01-warnings.md
Depends on: none
Priority: 2

# SPEC — ST7789-01: remove the libst7789.c unused-symbol warnings
## Context
- `sdk/display/libst7789.c` is the userspace ST7789 backend (`duneos_disp_ops`, `:243-249`). `capabilities.resolve` compiles it into every app that declares the `display` capability when `board.display.driver == st7789`. That covers 12 apps under `apps/user/` (launcher, g_shell, gfx_demo, snake, tetris, waves, files, wifi, radar, splash, drview, i2cscope). Apps are built with `-Wall -Wextra` (`tools/dbt/constants.py:66-67`) and without `-Werror`.
- Only one macro decides the behaviour: `DUNEOS_DISPLAY_DEV_INDEX`. `tools/dbt/boardgen.py:61-87` (`_display_block`) emits it only when the board has no PSRAM and `display.spi_id` matches an `spi:` entry with `role: raw`. In every other case it emits `DUNEOS_DISPLAY_DEV "/dev/fb0"` (PSRAM) or nothing, and it never emits `DUNEOS_DISPLAY_FREQ_HZ`, `_MADCTL`, `_SWAP_XY` or `_*_OFFSET` on the PSRAM path.
- How each board falls, from the current `board.yaml` files:
  - **m5stack-cardputer**: no PSRAM, display `spi_id: 3` matches the raw bus at index 1, so `DEV_INDEX=1` is defined. Every symbol is used and nothing warns.
  - **lilygo-t-embed-cc1101**: `psram_size_mb: 8` (`board.yaml:8`), so `DEV_INDEX` is undefined. `st7789_backend_open` is reduced to `return NULL` (`:139-142`). That leaves `open_spi_dev` (`:55`) unreferenced, along with its parameter `c`, which `-Wextra` flags because `:57-61` never reads it. `gpio_set_out` (`:75`) is unreferenced too. These are the reported warnings, repeated once per display app.
  - **esp32s3-devkitc, qemu boards, kincony-A16, esp32c3/p4**: no `display:` block, so `capabilities.resolve` raises `CapabilityMissing` and the display apps are skipped. libst7789.c is never compiled on these boards, which makes "zero warnings" hold trivially there.
  - A latent third case: a non-PSRAM board with a display but no matching raw bus. It produces the same macro state as the T-Embed.
- When `DEV_INDEX` is undefined, `gpio_write`, `st_cmd`, `st_data` and `st_set_window` are still referenced by `st7789_backend_write_area`, so they do not warn. They are dead code at runtime, though, because `open` never returns a context.

## Scope
Edit `sdk/display/libst7789.c` so that it compiles with no warning under both macro states (`DUNEOS_DISPLAY_DEV_INDEX` defined and undefined). Guard or restructure the code; do not use `#pragma GCC diagnostic`, `-Wno-*`, `__attribute__((unused))` or `(void)` casts. The observable behaviour of the `duneos_disp_ops` vtable must stay the same on every board, which means `open` still returns NULL when `DEV_INDEX` is undefined.

## Acceptance criteria
- [ ] AC1 — With `.duneos_board` = `lilygo-t-embed-cc1101`, run `python tools/dbt.py buildall --clean` and capture the output. `grep -c "libst7789.c.*warning"` returns 0, and the summary line reports the same number of OK apps as before the change.
- [ ] AC2 — The same check as AC1 with `.duneos_board` = `m5stack-cardputer`: 0 matches, same OK count.
- [ ] AC3 — The same check with `.duneos_board` = `esp32s3-devkitc`: 0 matches. Display apps are expected to be skipped (CapabilityMissing), and the summary shows the same OK and skipped set as before.
- [ ] AC4 — On each board from AC1 and AC2, the byte size of every display app's built ELF/.dap in `apps/user/<app>/build/` is less than or equal to its size built from `main` before the change. The PR description records a before/after table per board and per app.
- [ ] AC5 — CardPuter path not altered: `xtensa-esp32s3-elf-objdump -d` of `apps/user/gfx_demo/build/libst7789.o`, built for m5stack-cardputer, is identical before and after the change apart from file paths and addresses. Equivalently, `xtensa-esp32s3-elf-size` reports the same `.text`/`.data`/`.rodata` for that object.
- [ ] AC6 — The source contains no warning suppression. `grep -nE "pragma GCC diagnostic|__attribute__\(\(unused\)\)|\(void\) *c\b" sdk/display/libst7789.c` returns nothing, and `git diff main -- tools/dbt/constants.py` is empty.
- [ ] AC7 — `python -m pytest tools/dbt/tests -q` passes with no new failures; in particular `test_pure_logic.py::test_display_resolves_to_the_board_s_backend` still passes.
- [ ] AC8 — LEG-37: this change alters what the T-Embed links (dead code removed from a dozen apps). After merge (Q3), someone flashes the T-Embed with the rebuilt apps, launches `launcher` and `gfx_demo`, and checks that they render as before through `/dev/fb0`. The result is recorded in the PR. The CardPuter is covered by AC5 (identical object code); if AC5 fails, a CardPuter on-hardware run of the same two apps becomes mandatory as well.

## Out of scope
- `tools/dbt/boardgen.py` and the macros it emits, every `board.yaml`, and all bspgen-generated files.
- Adding `-Werror` to the app CFLAGS (`tools/dbt/constants.py`), and warnings from any file other than libst7789.c.
- The kernel `st7789_hw.c` / `drv_fb_st7789`, `libdisp.c`, `gfx.c`, and the `disp_backend_ops_t` ABI. No `DUNEOS_ABI_VERSION` change: this is userspace only and no exported symbol changes.

## Risks
- **Dead path becomes live or a vtable entry disappears**: if a restructure removes or NULLs `write_area`/`close` when `DEV_INDEX` is undefined, a caller that never checks `open()` for NULL could jump through a NULL pointer. AC8 covers this on hardware, and every vtable member must stay non-NULL.
- **Link footprint (LEG-37)**: the T-Embed apps lose code, which is safe in direction but still a change in what the board links. Stack depth cannot grow from this change unless new helpers or frames are added on the CardPuter path, and AC5 forbids that.
- **Macro coupling**: on the PSRAM path the code must not reference macros boardgen does not emit (`DUNEOS_DISPLAY_FREQ_HZ`, `_MADCTL`, the offsets) or the build breaks. AC1 catches this.
- **Measurement trap ("Commit before you measure")**: the before/after sizes for AC4/AC5 must come from clean builds (`buildall --clean`) of a known `main` commit and of the branch commit, not from a dirty tree.

## Open questions
- Q1 — When `DEV_INDEX` is undefined, should the SPI/GPIO primitives that are dead at runtime (`gpio_write`, `st_cmd`, `st_data`, `st_set_window`) also be compiled out, which shrinks the T-Embed apps? The alternative is to move only `open_spi_dev`/`gpio_set_out` under the guard.
  Default: compile out every helper that is unreachable when `DEV_INDEX` is undefined, keeping the five vtable entries as valid functions (width/height/close keep working, write_area does nothing). This removes the warnings and the dead code together, and it satisfies "unchanged or smaller".
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should a regression gate be added, for example a pytest that regenerates `_board.h` for both macro states into `tmp_path` (per LEG-38) and compiles libst7789.c with host or Xtensa gcc using `-Wall -Wextra -Werror -fsyntax-only`?
  Default: no. The need sets acceptance on `dbt buildall` and existing tests only, and a compiler-dependent pytest raises the question of CI toolchain availability. Record it as a follow-up for the later app `-Werror` work.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Can AC8's T-Embed hardware run be waived if the T-Embed object diff shows pure removal?
  Default: no. CLAUDE.md's LEG-37 rule makes an on-board run mandatory for any change to what a physical board links, so the PR stays unmerged until someone runs the T-Embed check.
  Answer: the board run stays required as a check, but it no longer gates the merge — the PO waived pre-merge board runs for this stream on 2026-12-10 ("merge, if the board tests fail we'll fix later"). AC8 is recorded as a post-merge board check in the PR and the board-session script (PO, 2026-12-10).

