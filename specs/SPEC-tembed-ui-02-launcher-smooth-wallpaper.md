Status: APPROVED
Blocking questions: none
Files scope: sdk/ui/**, sdk/display/gfx.c, sdk/display/include/duneos/gfx.h, sdk/image/libimage.c, sdk/image/include/duneos/image.h, sdk/log/dlog.c, sdk/log/include/duneos/dlog.h, apps/user/launcher/**, apps/user/settings/settings.c, apps/user/settings/duneos.yaml, apps/user/drview/duneos.yaml, apps/user/snake/snake.c, apps/user/radar/radar.c, apps/system/wifi_daemon/wifi_daemon.c, apps/system/battery_daemon/battery_daemon.c, apps/system/battery_pub/battery_pub.c, apps/system/kb_iomatrix/kb_iomatrix.c, apps/system/telnet_shell/telnet_shell.c, apps/system/iconcache/iconcache.c, tools/dbt/manifest.py, tools/dbt/builder.py, tools/dbt/rambudget.py, tools/dbt/tests/test_wallpaper_streamed.py, tools/dbt/tests/test_rambudget.py, tools/dbt/tests/test_gfx_apps_flush.py, tools/dbt/tests/test_manifest*.py, tools/dbt/tests/test_tembed_ui_02_*.py, tests/host/Makefile, tests/host/test_ui_*.c, tests/host/test_dlog.c, tests/host/test_gfx_band.c, tests/host/test_launcher_model.c, boards/*/ram_budget.yaml, profiles/cardputer-*/profile.yaml, profiles/t-embed-*/profile.yaml, docs/dev/sdk/graphics.md, docs/dev/sdk/ui-toolkit.md, docs/dev/sdk/app-manifest.md, docs/dev/psram-app-exec.md, docs/dev/dbt/system-images.md, docs/user/the-launcher.md, docs/adr/038-userspace-logging.md, docs/adr/054-persisted-system-preferences.md, docs/adr/058-gfx-drawing-models.md, docs/adr/README.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md, specs/SPEC-tembed-ui-02-launcher-smooth-wallpaper.md
Depends on: none (TEMBED-UI-01, #195, is merged)
Priority: 1
Delivered when: the orchestrator opens the PR and stops, and these board runs pass before merge. (1) T-Embed, profile t-embed-release, `wallpaper: dune.dr`, theme `catppuccin-dark`. On the category screen and inside one app carousel, read the `frame:` lines of `/sd/log/launcher.log` on `main` and on the branch. On the branch, the first frame and avg_us are lower than on `main` for both screens. The app-carousel avg_us is no higher than the category-screen avg_us. `sd_opens` stays at 0 when you step back and forth after one full pass. (2) CardPuter, profile cardputer-full, with and without the wallpaper: navigation and display show no regression, the launcher still embeds `heap_size: 6144`, and `dbt system size --profile cardputer-full` passes. (3) Per Q10's default: on the T-Embed, launch an app and return to the launcher 5 times. No `alloc failed` line may appear in `klog`.

# SPEC — TEMBED-UI-02: smooth T-Embed launcher with the wallpaper on, no flash write per frame

## Context

TEMBED-UI-01 (#195) added input coalescing (`lm_drain`), icon path resolution cached per (item, size) (`ui_icon_path_cached`, `s_icon_src`/`s_cat_src` in `apps/user/launcher/launcher.c`), and one flush per update for the STREAM apps on fb0. The owner measured the T-Embed (t-embed-release): the launcher's first frame takes 0.71-0.92 s with `wallpaper: dune.dr` and 0.27 s without it. The app carousel feels slower than the category screen.

What the code does today:

- **Wallpaper.** `ui_wallpaper_draw()` → `ui_wallpaper_blit()` (`sdk/ui/ui_wallpaper.c`) opens the `.dr` file on every call. It then does `lseek` + `read` per clipped row through a `GFX_MAX_ROW_PX` stack row. The launcher calls it through `s_car.bg_fn = wallpaper_bg` over the whole carousel rectangle, every frame (`ui_carousel_draw`, `sdk/ui/ui_carousel.c`).
- **Icons.** `draw_at()` calls `duneos_image_blit_dr()` (`sdk/image/libimage.c`), which opens and streams each visible icon's `.dr` on every frame. That is up to 2·(`UI_ICON_SIZES`−1)+1 = 5 slots. Only the path is cached, not the pixels.
- **Display.** The launcher opens `gfx_open_mode(GFX_MODE_STREAM)`. On fb0, `render_home()` ends in `ui_flush()` → `gfx_flush()` → `ioctl(FB_FLUSH)`, a full 320×170 push (108,800 B). `FB_FLUSH_RECT` exists (`fb_ioctl.h`, `drv_fb_st7789.c:150`). It is reached today only through `gfx_frame_region()`. A `gfx_region` function is named in ADR 058 and `test_gfx_apps_flush.py`, but it does not exist. `/dev/fb0` has no read-back, so the app must keep its own copy of the background. `ui_statusbar_top_poll()` repaints the top bar in the idle tick with no flush. On fb0 that repaint never reaches the panel until the next navigation.
- **Shared bus.** On the T-Embed, the SD card and the display share one SPI bus (`DUNEOS_SD_BUS_SHARED` / `DUNEOS_DISPLAY_BUS_SHARED`).
- **Logging.** `sdk/log/dlog.c` writes to `/sd/log` when `stat("/sd")` succeeds, otherwise to `/log` on the flash LittleFS. It does open-append-close per line. `frame_done()` writes one line every `FRAME_LOG_EVERY` (8) frames, and the launcher is relaunched after every app. So on a board without an SD card, navigation writes flash. Other `dlog` writers: `wifi_daemon` (a retry line every backoff period, capped by `MAX_BACKOFF_S` 60 s), settings, snake, radar, battery_daemon, battery_pub, kb_iomatrix, telnet_shell, iconcache.
- **Memory.** The launcher manifest declares `heap_size: 6144` (MEM-01). It is the same for every board, and `malloc` beyond that pool returns NULL. On a PSRAM board, a pool larger than `DUNEOS_POOL_EXTERNAL_MIN` (8192, `app_heap.h`) is placed in PSRAM (`duneos_heap_pool_route`). The manifest has no per-board field: `tools/dbt/manifest.py` `_KNOWN_FIELDS`. `tools/dbt/rambudget.py` charges every heap pool on a PSRAM board to internal RAM, including the WiFi-floor rows against `wifi_baseline`.
- **Existing gate.** `tools/dbt/tests/test_wallpaper_streamed.py` forbids `duneos_image_load_dr`/`gfx_canvas_new` in `launcher.c` and `ui_wallpaper.c`. ADR 054 states that the launcher never buffers a wallpaper. This need deliberately supersedes both on PSRAM boards.
- **Board facts.** The T-Embed has PSRAM and fb0, a 320×170 panel and `catppuccin-dark` in `ui_themes_table.h`. The CardPuter has no PSRAM and no fb0: draws reach the panel through libdisp at draw time, and its panel is 240×135. A PSRAM fact reaches apps through `/board.info` (`psram:`) and `DUNEOS_DISPLAY_DEV "/dev/fb0"` in `<duneos/board.h>`. The kernel-side `DUNEOS_PSRAM_SIZE_MB` is not visible to apps.
- **Flash margin.** TEMBED-UI-01 had to shrink the launcher and reshuffle `profiles/cardputer-release` and `cardputer-full` (commits c313e3c6, 1c47664f, 1863505e) to keep the 10% sysbin margin (`system.py` `SYSBIN_MARGIN_PERCENT`).

## Scope

1. **Wallpaper cache.** Decode the wallpaper once per launcher run, and again after an in-process `ui_wallpaper_save()`, into one buffer of screen width × screen height pixels. Each frame restores the rows it repaints from RAM. When the buffer cannot be allocated (CardPuter), streaming stays, but only for the rows of the repainted rectangles (Q4).
2. **Icon pixel cache.** Keep decoded `.dr` pixels in RAM, keyed by item + size + theme, bounded by named constants, with LRU eviction. Invalidate it when iconcache exits (where `icon_cache_reset()` runs today) and when the theme changes. With no memory for it, the current streamed blit stays.
3. **Partial repaint and flush.** Compute the dirty rectangles of each transition: selection move, screen change, status-bar poll. Repaint only those rectangles. On fb0, flush them with `FB_FLUSH_RECT`, never `FB_FLUSH`, after a navigation. Log the flushed size.
4. **No flash write per frame or per navigation.** On the `/log` backend the launcher's frame statistics and per-run INFO lines write nothing. Audit the other `dlog` writers in `apps/`.
5. **Profiling.** Frame statistics per screen (category screen vs app carousel), keeping n/avg/max/intents, plus the flushed size and the files opened during frames.
6. **T-Embed memory.** The T-Embed launcher gets a PSRAM pool large enough for items 1 and 2 (Q1). The CardPuter launcher keeps `heap_size: 6144`. `rambudget.py` charges a pool routed to PSRAM to PSRAM.
7. **No magic values.** Buffer sizes derive from the screen size (`gfx_get_info`/`ui_screen_w/h`), `UI_ICON_SIZES`, `UI_ICON_SIZE_MAX` or launcher constants (`LM_MAX_APPS`). Cache bounds are named `#define`s.
8. **Tests and docs.** Host suites for the caches and the dirty-region computation. Updated gate tests, docs, ADR addenda, ROADMAP and CHANGELOG.

## Acceptance criteria

- [ ] AC1 — **Wallpaper is read once.** `tests/host/test_ui_wallpaper.c` (extended, built from the shipped `sdk/ui/ui_wallpaper.c`) has a case with an allocator that can hold the buffer. It draws ≥ 3 frames of different rectangles. The wallpaper file is `open()`ed exactly once and no `read`/`lseek` happens after the first decode. Every restored pixel equals the pixel the streamed path writes for the same rectangle.
- [ ] AC2 — **Buffer size comes from the screen.** The same suite asserts that the wallpaper buffer request is exactly `w × h × sizeof(uint16_t)` for stub screens of 320×170 and 240×135. A `.dr` wider or taller than the screen, or with a bad header, falls back to the plain background with one negative errno, as today.
- [ ] AC3 — **Fallback when allocation fails (CardPuter).** In `test_ui_wallpaper`, the allocation is attempted at most once per process, never per frame. Each draw reads exactly the rows of the requested rectangle intersected with the image: count of `read` calls = rows of the intersection. Zero `malloc` during draws: the existing `CHECK_INT(s_malloc_calls, 0)` assertions still hold for draws.
- [ ] AC4 — **Wallpaper pref change.** In `test_ui_wallpaper`, after `ui_wallpaper_save("<other>.dr")` the next draw decodes the new file once. After `ui_wallpaper_save(NULL)`, no cached pixel is used and the rectangle is filled with `bg`.
- [ ] AC5 — **Icon cache behaviour.** A new host suite `tests/host/test_ui_icon_cache.c`, listed in `TESTS` in `tests/host/Makefile`, built from the shipped SDK sources with `open`/`read`/`close` counted, passes these cases:
  - hit: same item+size+theme twice gives 0 opens the second time;
  - miss: first display gives 1 open;
  - LRU eviction: capacity + 1 distinct keys re-reads only the least recently used one;
  - theme change: same item+size under another theme is a miss;
  - invalidation: after the reset that follows iconcache's exit, every key is a miss;
  - size: the same item at another size is a miss;
  - a missing file is not cached as present.
- [ ] AC6 — **Icon cache memory.** The cache reserves its memory once, at initialisation: `malloc` count is constant across ≥ 10 frames that include misses and evictions. The capacity is a named constant (or init parameter) expressed from `UI_ICON_SIZES`, `UI_ICON_SIZE_MAX` and the launcher's `LM_MAX_APPS` (Q3). No numeric literal appears in the sizing expression.
- [ ] AC7 — **No-cache path unchanged.** When the cache cannot be allocated, the carousel blits through `duneos_image_blit_dr()` as today. `test_ui_icon_path` passes unchanged. `apps/user/drview`, which links `ui_carousel.c` without a cache, builds and keeps its behaviour.
- [ ] AC8 — **Dirty-region computation.** A new host suite `tests/host/test_ui_carousel_dirty.c` (in `TESTS`) tests the pure dirty-region function for both geometries, 320×170 and 240×135, with the launcher's bar height. It asserts:
  - (a) a selection move within one screen yields rectangles whose summed area is strictly below `w × h`;
  - (b) rendering frame N and frame N+1 into two host canvases and diffing them finds every changed pixel inside the rectangles of (a);
  - (c) a screen change (category ↔ apps) yields the full carousel area plus both bars;
  - (d) a status-bar poll yields the top bar rectangle only.
- [ ] AC9 — **Rect flush on fb0.** `tests/host/test_gfx_band.c` (extended, `gfx.c` with `ioctl` stubbed) asserts the gfx entry point the launcher uses for a partial update. On an fb0 context it issues one `FB_FLUSH_RECT` per rectangle, with the exact rectangle, and zero `FB_FLUSH`. On a libdisp context it issues no fb ioctl. `test_gfx_apps_flush.py` still passes, and its regex names that entry point if it is new.
- [ ] AC10 — **Top bar refresh.** When `ui_statusbar_top_poll()` repaints in the idle tick on fb0, the launcher flushes the top-bar rectangle, and only that rectangle. This is covered by AC8 (d) plus a check in `tools/dbt/tests/test_tembed_ui_02_launcher.py` that the poll's non-zero return is followed by a rect flush in `launcher.c`. Read from the git index, with a failing counter-example built under `tmp_path`.
- [ ] AC11 — **dlog SD-only path.** A new host suite `tests/host/test_dlog.c` (in `TESTS`), built from the shipped `sdk/log/dlog.c` with `stat`/`open`/`write` stubbed:
  - with `/sd` absent, the SD-only path (Q5) makes zero `open()` calls;
  - with `/sd` present, it appends to `/sd/log/<app>.log`;
  - plain `dlog()` keeps today's fallback to `/log/<app>.log`.
- [ ] AC12 — **Launcher logging per frame.** `tools/dbt/tests/test_tembed_ui_02_launcher.py` checks `launcher.c` from the git index. Every `dlog` call in the code that runs per frame or per input event (today `frame_done`, `render_home`, `wallpaper_bg`, the icon providers and the main-loop body), and each per-run INFO line (`frame: first …`, `launching …`), uses the SD-only path. Only W/E-level lines may reach `/log`. A failing counter-example is built under `tmp_path`.
- [ ] AC13 — **dlog audit.** An addendum to `docs/adr/038-userspace-logging.md` holds a table of every `dlog`/`DLOG*` call site in `apps/`, classified as once per run, per user event, or periodic. No call site in `apps/` writes per frame. `wifi_daemon`'s retry line is rate-limited per Q6 and listed as such.
- [ ] AC14 — **Frame log format.** The launcher's frame log writes, every `FRAME_LOG_EVERY` frames of a given screen:
  `frame: screen=<cats|apps> n=<N> avg_us=<a> max_us=<b> flush_px=<avg flushed pixels> sd_opens=<files opened during frames> intents=<k>`
  The figures are per screen and never reset in a run. The `frame: first … us` line is kept. The format is documented in `docs/dev/psram-app-exec.md`, and the stale `icon_avg_us` field is removed from that page.
- [ ] AC15 — **Per-board heap.** A pytest in `tools/dbt/tests/test_manifest*.py` or `test_tembed_ui_02_*.py` checks the embedded launcher manifest. For a board with `psram_size_mb > 0` it carries the PSRAM heap value (Q1). For `m5stack-cardputer` it carries `heap_size: 6144`. The dbt-only field never appears in the embedded manifest (`embedded_manifest()`).
- [ ] AC16 — **T-Embed heap matches its uses.** A pytest computes the sum below and asserts that the launcher's PSRAM heap value is ≥ the sum and < the sum + 4096:
  - wallpaper bytes, from `display.width × display.height × 2` of `boards/lilygo-t-embed-cc1101/board.yaml`;
  - plus the icon-cache bytes, from the named constants parsed from their header;
  - plus the 6144 B MEM-01 baseline.
- [ ] AC17 — **RAM budget model.** `tools/dbt/tests/test_rambudget.py` gains a case: on a PSRAM board, an app heap above `DUNEOS_POOL_EXTERNAL_MIN` is not charged to the internal-RAM rows or the WiFi-floor rows. The threshold is parsed from `kernel/duneos_kernel/include/duneos/app_heap.h`, not restated. The existing cases pass.
- [ ] AC18 — **Size gates.** `python3 tools/dbt.py system size --profile <p>` exits 0 for `cardputer-release`, `cardputer-full`, `t-embed-release` and `t-embed-full` after `dbt system build`. That covers the sysbin 10% margin and the RAM budget. Profile edits needed to hold the margin are listed in the PR.
- [ ] AC19 — **Wallpaper gate rewritten.** `tools/dbt/tests/test_wallpaper_streamed.py` expresses the new rule and passes:
  - the launcher still opens `GFX_MODE_STREAM` only;
  - `ui_wallpaper.c` keeps a streamed path;
  - the CardPuter launcher pool (6144) is smaller than a 240×135 wallpaper buffer, so that board streams.

  Its failing counter-example still fails.
- [ ] AC20 — **No kernel or ABI change.** `git diff main --stat -- kernel/ arch/ main/ libdune/ lib/ boards/*/board.yaml` is empty, and `DUNEOS_ABI_VERSION` in `abi.h` is unchanged.
- [ ] AC21 — **Builds and gates.** `make -C tests/host test`, `python3 tools/dbt.py test` (including `test_magic_literals.py`) and `python3 tools/dbt.py buildall` for both `m5stack-cardputer` and `lilygo-t-embed-cc1101` pass, run after the commit (the tests read the index).
- [ ] AC22 — **Docs.** `TEMBED-UI-02` appears in `ROADMAP.md`, `CHANGELOG.md`, `docs/adr/054-persisted-system-preferences.md` (wallpaper addendum superseding "never buffers"), `docs/adr/058-gfx-drawing-models.md` (partial flush), `docs/adr/038-userspace-logging.md`, `docs/dev/sdk/graphics.md` or `docs/dev/sdk/ui-toolkit.md` (caches, rect flush) and `docs/dev/sdk/app-manifest.md` (the new field). Each mention describes the delivered behaviour.

## Out of scope

- Any kernel, HAL, loader, libdune or `lib/` change. This includes a new fb0 ioctl, an fb0 read-back, a PSRAM allocation export or a writable `/dev/klog`. No change to `abi.h`.
- bspgen-generated files and `board.yaml`.
- Moving the CardPuter launcher to BANDED/BUFFERED, or fixing CardPuter flicker.
- iconcache rendering, the theme table and the `.dr` format.
- `logd` rotation, and changing plain `dlog()`'s `/log` fallback for other apps.
- New launcher features: animation, layout, gestures.

## Risks

- **PSRAM pool on every relaunch** (Lesson SUP-03, MEM-01). The launcher's pool is freed at each handoff (ADR 031) and asked for again on relaunch. If PSRAM fragments, `duneos_launch_heap_check` refuses the launch and the home screen is gone. That is why Q3's bound matters and why the Q10 relaunch check is in the board run.
- **Flash margin.** The launcher, settings (links `ui_wallpaper.c`) and every app linking `gfx.c` grow in cardputer-release and cardputer-full, which already sit near the 10% margin (c313e3c6, 1c47664f, 1863505e).
- **Stack (LEG-37).** The launcher's floor is 5552 B. Its scan path goes through an indirect call that `stackusage.py` cannot follow. A new local on the draw path can overflow silently. Keep new buffers off the stack.
- **RAM budget.** If `rambudget.py` is not taught the PSRAM route, the T-Embed's WiFi-up scenario fails falsely: a pool of several hundred KiB charged against `wifi_baseline` 184,259 B. If the route is modelled wrongly, a real internal-RAM shortfall is hidden.
- **Stale cache.** If the pixel cache is not invalidated where `icon_cache_reset()` runs, freshly rendered icons stay generic until the next relaunch.
- **fb0 per-row cost.** On fb0, STREAM still writes per row (`FB_SET_POS` + `write`). The win comes from fewer rows and no SD access, not from that path.
- **Gate contradiction.** `test_wallpaper_streamed.py` and ADR 054 contradict the new design until both are updated in the same change.
- **Commit before measuring.** The tests read the git index, so run the gates after the commit.

## Open questions

- Q1 — How does the T-Embed launcher get a pool big enough while the CardPuter keeps 6144 B? (a) A dbt-only manifest field `heap_size_psram:`. The builder substitutes it for `heap_size` when the target board has `psram_size_mb > 0` and drops it before embedding. (b) Raise `heap_size` for every board. (c) A kernel PSRAM-allocation export (ABI bump).
  Default: (a). It is tooling-only and needs no kernel change or ABI bump. The CardPuter is untouched. Above `DUNEOS_POOL_EXTERNAL_MIN`, the pool already lands in PSRAM.
  Answer: (a). It is tooling-only and needs no kernel change or ABI bump. The CardPuter is untouched. Above `DUNEOS_POOL_EXTERNAL_MIN`, the pool already lands in PSRAM. (default applied automatically)
- Q2 — How does the SDK choose cached or streamed? (a) Allocation-driven: try once at init and fall back to streaming. (b) A board fact (`/board.info` `psram:` or `DUNEOS_DISPLAY_DEV`).
  Default: (a), with one `dlog` line on the SD-only path naming the chosen mode and size. It needs no board knowledge in the SDK and degrades safely.
  Answer: (a), with one `dlog` line on the SD-only path naming the chosen mode and size. It needs no board knowledge in the SDK and degrades safely. (default applied automatically)
- Q3 — How large is the icon cache? (a) The current view plus one step either side, 15 (item, size) entries: cheap, but a steady scroll still reads 3-4 files per step. (b) Every (item, size) of the largest carousel, `LM_MAX_APPS` × `UI_ICON_SIZES`, reserved per size class at the exact sizes from `ui_icon_sizes()`, with LRU across screens. (c) A fixed byte cap.
  Default: (b). It is the only option that gives zero SD reads after one pass inside any category and on the category screen, which is the owner's goal. Its cost on the T-Embed's 64/40/32 px slots is about 430 KB of PSRAM, plus 108,800 B for the wallpaper. The relaunch risk above is checked by Q10.
  Answer: (b). It is the only option that gives zero SD reads after one pass inside any category and on the category screen, which is the owner's goal. Its cost on the T-Embed's 64/40/32 px slots is about 430 KB of PSRAM, plus 108,800 B for the wallpaper. The relaunch risk above is checked by Q10. (default applied automatically)
- Q4 — What is the CardPuter wallpaper path? (a) Keep per-row SD reads, limited to the rows of the dirty rectangles. (b) A banded RAM cache.
  Default: (a). A 64,800 B buffer cannot fit the 6 KiB pool or the arena margin, and the RAM budget forbids it. Fewer repainted rows reads proportionally less.
  Answer: (a). A 64,800 B buffer cannot fit the 6 KiB pool or the arena margin, and the RAM budget forbids it. Fewer repainted rows reads proportionally less. (default applied automatically)
- Q5 — What is the flash-safe logging mechanism? (a) A new SDK entry point that writes only when the backend is `/sd`, and is a no-op otherwise. (b) A level floor on the `/log` backend for every app. (c) Route the lines to klog (needs a kernel export).
  Default: (a). It keeps the figures in RAM without an SD card and leaves other apps' semantics unchanged.
  Answer: (a). It keeps the figures in RAM without an SD card and leaves other apps' semantics unchanged. (default applied automatically)
- Q6 — `wifi_daemon` writes its "no known network in range, retry in N s" line every backoff period (≤ 60 s), which reaches flash without an SD card.
  Default: write it only when the backoff value changes, so it goes silent once the backoff reaches `MAX_BACKOFF_S`. No other audited writer needs a change unless the audit finds one per frame.
  Answer: write it only when the backoff value changes, so it goes silent once the backoff reaches `MAX_BACKOFF_S`. No other audited writer needs a change unless the audit finds one per frame. (default applied automatically)
- Q7 — Are the launcher's per-run INFO lines (`frame: first`, `launching %s`) "per navigation"?
  Default: yes. The launcher is relaunched after every app, so these lines also use the SD-only path. W/E lines keep plain `dlog()`.
  Answer: yes. The launcher is relaunched after every app, so these lines also use the SD-only path. W/E lines keep plain `dlog()`. (default applied automatically)
- Q8 — Which fields go in the frame log?
  Default: AC14's format. `sd_opens` makes "zero SD reads per frame" observable on the board.
  Answer: AC14's format. `sd_opens` makes "zero SD reads per frame" observable on the board. (default applied automatically)
- Q9 — The top bar repainted by `ui_statusbar_top_poll()` is never flushed on fb0.
  Default: flush the top-bar rectangle when the poll repaints (AC10). It is a "bars as needed" case and follows ADR 058's one-flush-per-update rule.
  Answer: flush the top-bar rectangle when the poll repaints (AC10). It is a "bars as needed" case and follows ADR 058's one-flush-per-update rule. (default applied automatically)
- Q10 — Should the board run add a relaunch check for the PSRAM pool?
  Default: yes. On the T-Embed, return to the launcher 5 times after launching an app, with no `alloc failed` in `klog`. It is a cheap guard against the SUP-03-class risk.
  Answer: yes. On the T-Embed, return to the launcher 5 times after launching an app, with no `alloc failed` in `klog`. It is a cheap guard against the SUP-03-class risk. (default applied automatically)
