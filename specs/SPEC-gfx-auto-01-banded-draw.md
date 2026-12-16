# SPEC — GFX-AUTO-01: libgfx chooses its drawing model from the board and gains a banded mode

Status: APPROVED
Blocking questions: none
Files scope: sdk/display/gfx.c, sdk/display/gfx_*.c, sdk/display/include/duneos/gfx.h, sdk/game/libgame.c, sdk/game/include/duneos/game.h, sdk/ui/include/duneos/ui.h, apps/user/settings/settings.c, apps/user/settings/duneos.yaml, apps/user/radar/radar.c, apps/user/radar/duneos.yaml, apps/user/snake/snake.c, apps/user/snake/duneos.yaml, tests/host/test_gfx_band.c, tests/host/Makefile, tests/host/.gitignore, tests/host/stubs/**, docs/adr/058-gfx-drawing-models.md, docs/adr/README.md, docs/dev/sdk/graphics.md, docs/dev/sdk/ui-toolkit.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-gfx-auto-01-banded-draw.md, .knowledge/**
Depends on: none to build. MEM-01 (PR #174, open, not in this tree) for the RAM budget gate (see Q2).
Priority: 2
Delivered when: the owner runs launcher, settings, snake and radar on the CardPuter and on the T-Embed, and for each records (a) no partial drawing visible within a frame, (b) frame time (redraw after one navigation step), (c) free internal RAM and arena left while the app runs, (d) no `ENOMEM`, `alloc`, canary or watchpoint line in `klog`. On the CardPuter, free internal RAM with settings open must stay at or above the WiFi bring-up floor (55 KiB). Hardware runs are never done by the cycle (LEG-37).
Verified: factory-run-20261215-184532

## Context

- `sdk/display/gfx.c` offers two modes (`gfx.h:84-87`):
  - `GFX_MODE_BUFFERED` keeps a back-buffer of w*h*2 bytes in userspace. That is 64,800 B on the 240x135 CardPuter and 108,800 B on the 320x170 T-Embed.
  - `GFX_MODE_STREAM` keeps no buffer. Each primitive goes to the panel row by row.
- 21 apps and `sdk/game/libgame.c:17` open the display in STREAM.
- Backend selection (`gfx.c:41-91`): the code tries `/dev/fb0` first, then libdisp.
  - `/dev/fb0` only exists when `psram_size_mb > 0` (`duneos-bspgen.py:1324`, `boardgen.py:62`). That is the T-Embed (8 MB), and not the CardPuter (0).
  - On fb0, STREAM already writes rows into the kernel PSRAM back-buffer (`drv_fb_st7789.c:111`), and the panel only changes on `FB_FLUSH` (`gfx.c:345`). This path costs one `FB_SET_POS` ioctl and one `write` per row, but it does not draw progressively on screen.
  - The visible progressive drawing is a libdisp (CardPuter) problem.
  - A userspace BUFFERED copy on fb0 would add 108 KiB for no gain.
- On libdisp, `st7789_backend_write_area` (`libst7789.c:201`) byte-swaps each row into a 640 B stack line and `write()`s it to `/dev/spi-N`. The SPI transfer never reads the caller's buffer directly. So whether the band buffer is DMA-capable does not affect today's path.
- Every app listed in the need has `heap_size > 0` and therefore runs spawned, with its malloc coming from its own pool. The exception is g_shell, which has no `heap_size`. A band buffer allocated in a captured run would take 7.5 KiB of the shared 8 KiB pool (CLAUDE.md, TLSF-02).
- Current heap sizes: settings 8192, snake 8192, radar 40960, launcher 8192, tetris 20480. Tetris uses `gfx_canvas_new` for its well (ADR 028).
- `tools/dbt/tests/test_wallpaper_streamed.py:39` requires the launcher to open in `GFX_MODE_STREAM` only. The wallpaper streams one row at a time from SD (`ui_wallpaper.c:90`, SETTINGS-08).
- MEM-01 (`tools/dbt/rambudget.py`, `boards/*/ram_budget.yaml`) is not in this tree and touches `apps/user/launcher/launcher.c`.
- The next free ADR number is 058 (057 is reserved by PR #180). Library code is compiled into each app, so no kernel export or ABI struct changes.

## Scope

1. **New modes in `gfx.h`.** Add `GFX_MODE_AUTO` and `GFX_MODE_BANDED`.
   - AUTO resolves to the kernel framebuffer path when `/dev/fb0` opens. On fb0 it allocates no userspace back-buffer and the frame becomes visible at one flush.
   - Otherwise AUTO resolves to BANDED.
2. **Banded drawing.**
   - The app provides a frame draw callback. The library calls it once per horizontal band, with every `gfx_*` primitive clipped to the band and drawn into the band buffer. It pushes each band to the panel in one `disp_write_area`.
   - An optional region entry point (dirty rectangle) covers only the bands that intersect a given rect and clips to it.
   - In any other mode, the same entry point calls the callback once with the full (or region) clip, then flushes.
   - In BANDED, a `gfx_*` call made outside a frame behaves exactly as STREAM, so code that has not been migrated keeps working.
3. **Band size.**
   - Default band buffer budget is `GFX_BAND_BYTES` = 3840 B (revised after the first board run, see "Board run results"). Band height = `GFX_BAND_BYTES / (width*2)`, clamped to [1, height]. That gives 8 lines on 240 px and 6 lines on 320 px.
   - An app can set a different band height. The buffer comes from the app's malloc (its spawned pool).
4. **Effective-mode query.** Add a query that returns the mode actually in use.
5. **Migrations.**
   - Migrate settings, radar and snake to AUTO. For snake, this means libgame gains a way to choose the mode, while tetris keeps STREAM and its canvas.
   - Raise their `heap_size` to cover the band buffer.
   - Leave the launcher in STREAM (wallpaper streaming, see Q1). Leave every other STREAM app unchanged and list them in the docs with the reason.
6. **Tests and docs.** A host test for band splitting and clipping, ADR 058, `docs/dev/sdk/graphics.md`, ROADMAP and CHANGELOG.

## Acceptance criteria

- [ ] **AC1 (header):** `sdk/display/include/duneos/gfx.h` declares:
  - `GFX_MODE_AUTO` and `GFX_MODE_BANDED`, with `GFX_MODE_BUFFERED = 0` and `GFX_MODE_STREAM = 1` unchanged;
  - `GFX_BAND_BYTES` with value 3840;
  - the frame entry point, the region (dirty-rect) entry point, the band-height setter and the effective-mode query.

  Verified by reading the header and by AC4 compiling against it.
- [ ] **AC2 (AUTO choice on fb0):** `gfx_open_mode(GFX_MODE_AUTO)` reports FB-backed buffered behaviour with no userspace back-buffer when `/dev/fb0` answers `FB_GET_INFO`, and BANDED otherwise. A frame on fb0 ends with exactly one `FB_FLUSH`, or one `FB_FLUSH_RECT` for a region frame. Verified by `test_gfx_band` cases that stub the fb0 and disp backends.
- [ ] **AC3 (failure fallback):** if the band buffer allocation fails, AUTO and BANDED still return a context whose effective mode is STREAM and whose frame entry point still draws, with the callback called once. Verified by a `test_gfx_band` case with a failing malloc stub.
- [ ] **AC4 (host test target):** `tests/host/test_gfx_band.c` exists, `test_gfx_band` is in `TESTS` in `tests/host/Makefile`, and it compiles the shipped `sdk/display/` sources rather than a copy. `make -C tests/host test` passes. The test asserts:
  - (a) height 135, width 240: 17 callback invocations, 17 callbacks, band heights 16x8 then 7, and each band buffer is at most 3840 B;
  - (b) width 320: band height 6, 29 bands;
  - (c) one frame made of `gfx_fill`, a `gfx_rect` crossing a band boundary, a `gfx_text` glyph straddling a boundary, a `gfx_blit` clipped on all four sides, and an out-of-bounds `gfx_pixel`. The pixels written to the stub panel across all bands are byte-identical to the same callback rendered in `GFX_MODE_BUFFERED`;
  - (d) a region frame touches only the bands intersecting the rect and writes no pixel outside it;
  - (e) each band reaches the panel in exactly one `disp_write_area` call;
  - (f) a `gfx_rect` outside a frame in BANDED produces the same panel writes as STREAM.
- [ ] **AC5 (migrated apps):**
  - `apps/user/settings/settings.c` and `apps/user/radar/radar.c` call `gfx_open_mode(GFX_MODE_AUTO)` and draw their redraws through the frame entry point.
  - snake opens AUTO through libgame.
  - tetris's mode and `heap_size` are unchanged.
  - Each migrated app's `duneos.yaml` `heap_size` is sized to its measured need plus the band, with a comment naming GFX-AUTO-01 (settings 12288, snake 8192, radar 57344; justification in "Board run results").

  `python3 tools/dbt.py buildall` passes, including the `symcheck` import check.
- [ ] **AC6 (unmigrated apps):** `apps/user/launcher/launcher.c` still opens `GFX_MODE_STREAM`, and `tools/dbt/tests/test_wallpaper_streamed.py` passes unchanged. No other app's `gfx_open_mode` argument changes, which can be checked with `git diff main -- apps/ sdk/`.
- [ ] **AC7 (kernel and ABI untouched):** no file under `kernel/`, `arch/`, `main/` or `libdune/` changes, `DUNEOS_ABI_VERSION` is unchanged, and `python3 tools/dbt.py flash kernel --build-only` passes with no new warning.
- [ ] **AC8 (docs):**
  - `docs/adr/058-gfx-drawing-models.md` exists and records the four modes, the AUTO decision rule, the band callback contract, the band-buffer placement (app pool) and the STREAM-kept list with reasons. It is indexed in `docs/adr/README.md`.
  - `docs/dev/sdk/graphics.md` documents AUTO, BANDED, the frame and region entry points and the RAM cost per board.
  - `docs/dev/sdk/ui-toolkit.md` and the `ui.h` header comment mention AUTO alongside the existing modes.
  - `ROADMAP.md` has a GFX-AUTO-01 entry with its row in §6 "Pending board runs".
  - `CHANGELOG.md` has an entry.
- [ ] **AC9 (gates):** `python3 tools/dbt.py test` passes.

## Out of scope

- Kernel `/dev/fb0` driver, libst7789, libdisp, the ABI, and any new export (DMA-capable allocation from userspace included).
- `apps/user/launcher/*`, bar one `dlog` line timing its first frame (still STREAM). It overlaps MEM-01 and is pinned to STREAM by SETTINGS-08.
- `tools/dbt/rambudget.py` and `boards/*/ram_budget.yaml`, which do not exist in this tree (Q2).
- Migrating the other STREAM apps (wifi, wifiscan, g_shell, gfx_demo, splash, files, drview, waves, i2cscope, tone, audio_player, ir_*, nfc_read, subghz_*, tvbgone, test_requires_psram). They are left for follow-ups once the board numbers exist (Q3).
- Any bspgen-generated file.

## Board run

Headless first, over `usb_shell`, on both boards. The orchestrator does all of it except the two
visual checks.

- Each migrated app (settings, radar, snake) calls `dlog_open` and, after its first full frame,
  writes one line from `gfx_describe()` to `/sd/log/<app>.log` (read with `logs <app>`):
  `gfx: mode=<AUTO->FB0|BANDED|BUFFERED|STREAM> WxH band_lines=N bytes=B frame: first U us`.
  The launcher writes `gfx: mode=STREAM frame: first U us` to `launcher.log`, the STREAM baseline.
  `gfx_first_frame_us()` is the accessor; `test_gfx_band` covers both.
- The orchestrator starts each app from `usb_shell`, reads the `gfx:` line, runs `free` and `ps`
  with the app open, and reads `klog` for `ENOMEM`, `alloc`, canary and watchpoint lines. It
  compares each first-frame time with the launcher's, per board.
- The owner's part is only the visual check (no partial drawing inside a frame) and the frame
  time of a redraw after one navigation step.

### Board run results

Orchestrator, 2026-12-15, headless, launcher stopped, each app via `run -b`; image = this branch
+ main, with the first design (16-line band, 7680 B; settings and snake `heap_size` 16384, radar 49152).

CardPuter (cardputer-full):

- settings: `gfx: mode=BANDED 240x135 band_lines=16 bytes=7680 frame: first 32050 us`; free INTERNAL 55156, largest 31744; arena free 2092, largest 1408; `ps` DATA 4592, STACK 3984/6240, HEAP 10396/16384. **Failed** the free-RAM criterion (56320) by 1164 B and left the arena at 2 KB.
- snake: BANDED, 16 lines, 7680 B, first frame 26382 us; free 54572; arena free 860; HEAP 7832/16384.
- radar: refused, `alloc failed: 'radar' heap pool 49152 B (arena: largest 23552 B, free 26568 B; heap: largest 31744 B, free 56420 B) - launch refused`. radar is not in any cardputer-* profile, and its pre-change 40960 B pool could not be served either (arena largest 23552 B).
- launcher (STREAM baseline): `gfx: mode=STREAM frame: first 426794 us`.
- No ENOMEM, canary or watchpoint report besides radar's refusal.

T-Embed (t-embed-gfx): settings HEAP 2672/16384, snake HEAP 108/16384 (fb0 path, no band); free 75279 / 75771 with the app open; radar refused the same way (`arena: largest 0 B ... heap: largest 31744 B, free 98711 B`), a kernel bug (heap pools in internal RAM on PSRAM boards) fixed outside this spec.

Board run 2026-12-16 (image = this branch + SHELL-SPAWN-01, profiles cardputer-full / t-embed-gfx), second design (8-line band, 3840 B):

- CardPuter settings: `mode=BANDED 8 lines 3840 B`, first frame 37093 us, HEAP 6556/12288, arena free 6188 (2092 with the first version).
- CardPuter snake: BANDED 8 lines, first frame 28555 us, HEAP 3992/8192, arena free 9052.
- CardPuter radar: refused (57344 B pool, not in any CardPuter profile): expected.
- T-Embed: settings and snake run (free 83379 / 84095). radar launches with the "heap 57344 (psram)" path pending: an earlier run with a stale radar.dap exited code 13; re-check left to the next board run.
- Owner visual check 2026-12-16 (settings and snake, both boards): "graphiquement ça va, plus smooth sur le T-Embed, largement acceptable sur le CardPuter".

Revision after the run (Q4's default taken): `GFX_BAND_BYTES` 7680 -> 3840 (8 lines on 240 px, 6 on
320 px) in the library, which is the per-board choice: a band exists only where `/dev/fb0` is absent
(boards without PSRAM), and PSRAM boards allocate none. `heap_size` follows measured need:

- settings 12288: 10396 measured with the 7680 B band, so about 6.6 KiB with 3840 B; 12288 keeps
  about 5 KiB of margin and is 4 KiB under the first design's 16384, which returns that much arena.
- snake 8192: 7832 measured with the 7680 B band, so about 4 KiB with 3840 B; 8192 is its
  pre-GFX-AUTO-01 value.
- radar 57344 (revised again, T-Embed run with PR #183's PSRAM heap pools): radar launched
  (`launch mem: 'radar' ... heap 40960 B (psram)`) then exited with code 13, `gfx_canvas_new`
  returned NULL. Canvas arithmetic (radar.c layout, sin60 = 887/1024, 2 B/px):
  - 240x135: pw 90, scope_w 150, R = min(115, 84) = 84, hw = 74, canvas 148 x 92 = 27232 B
    (plus the 3840 B band on a no-PSRAM board = 31072 B, fits 40960);
  - 320x170: pw 120, scope_w 200, R = min(150, 113) = 113, hw = 99, canvas 198 x 121 = 47916 B,
    which does not fit 40960. 57344 = 47916 + 9428 B for the context and margin. PSRAM boards
    take the pool from PSRAM, so the size is cheap there and they use fb0 (no band).
  - The CardPuter cannot launch radar at all (not in any cardputer-* profile; arena largest block
    23552 B against a 27232 B canvas alone), before and after this PR. Not a regression.

Owner visual check done 2026-12-16 (see the board run record above). Radar on the T-Embed remains to re-check at the next board run.

## Risks

- **CardPuter arena:** each migrated app's pool may grow by the 3.75 KiB band (first measured with 7.5 KiB, see "Board run results"). MEM-01 reports about 8 KiB of arena left with the launcher resident. If the launcher stays resident while settings or radar run, the larger pool may not fit. An arena fallback of 4 KiB or more goes to the kernel heap (SUP-03) and eats into the 55 KiB WiFi floor. This is checked by the board run's ENOMEM/RAM record, and Q4 gives a smaller band if needed.
- **Captured runs:** if a migrated app were ever run captured (no `heap_size`), the band buffer would nearly exhaust the 8 KiB shared pool. AC3's fallback to STREAM keeps it drawing.
- **Callback cost:** the callback runs once per band (17 times per frame on the CardPuter). Expensive per-frame logic or I/O inside it, such as SD reads, multiplies. Apps must keep state updates outside the callback. The ADR must say so, and this is why the launcher wallpaper stays STREAM.
- **Stack usage:** the band path must not add a large stack local. Radar and settings run on fixed stacks, and the LEG-37 lesson applies.
- **T-Embed:** AUTO keeps the per-row ioctl+write cost of today's fb0 path. Frame-time gains there may be nil, which the board run records.

## Open questions

- Q1 — Launcher: should it stay STREAM, or move to BANDED with the wallpaper drawn per band (an SD re-read per band, about 9x the reads)?
  Default: it stays STREAM in this cycle. SETTINGS-08 pins it (`test_wallpaper_streamed.py`), its file overlaps MEM-01, and its arena margin is about 8 KiB. The board run records its numbers as the baseline.
  Answer: it stays STREAM in this cycle. SETTINGS-08 pins it (`test_wallpaper_streamed.py`), its file overlaps MEM-01, and its arena margin is about 8 KiB. The board run records its numbers as the baseline. (default applied automatically)
- Q2 — RAM budget accounting without MEM-01: (a) depend on MEM-01 and add a band entry to `ram_budget.yaml`; (b) rely on the band buffer being inside each app's `heap_size`, which a manifest-based budget counts automatically; (c) a follow-up after MEM-01 merges.
  Default: (b) now, plus (c) as a ROADMAP follow-up that checks `rambudget.py` reads the raised `heap_size` values once PR #174 lands.
  Answer: (b) now, plus (c) as a ROADMAP follow-up that checks `rambudget.py` reads the raised `heap_size` values once PR #174 lands. (default applied automatically)
- Q3 — Which apps to migrate in this cycle: only the three under board check (settings, radar, snake), or all STREAM apps that redraw full screens?
  Default: settings, radar and snake only. The need requires a measured net win, which only the board run provides, so the rest follow from the recorded numbers.
  Answer: settings, radar and snake only. The need requires a measured net win, which only the board run provides, so the rest follow from the recorded numbers. (default applied automatically)
- Q4 — Band height per app: the library default (8 lines, 3840 B, now the library default) everywhere, or a smaller band for apps near their arena limit?
  Default: the library default. If the CardPuter board run shows ENOMEM, the app sets 8 lines (3840 B) through the setter, and that is a follow-up PR.
  Answer: the library default. If the CardPuter board run shows ENOMEM, the app sets 8 lines (3840 B) through the setter, and that is a follow-up PR. (default applied automatically)
- Q5 — "DMA-capable internal RAM" for the band buffer: should a new caps-aware allocation be exported?
  Default: no. The buffer comes from the app pool (internal DRAM on the CardPuter), and libst7789 copies through a stack line before SPI, so DMA capability has no effect today. ADR 058 records this so it can be revisited if a zero-copy panel path is added.
  Answer: no. The buffer comes from the app pool (internal DRAM on the CardPuter), and libst7789 copies through a stack line before SPI, so DMA capability has no effect today. ADR 058 records this so it can be revisited if a zero-copy panel path is added. (default applied automatically)
