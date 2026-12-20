Status: APPROVED (orchestrator, owner request 2026-12-20; drafted by factory-planner)
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-led-ring-01-encoder-ring-feedback.md, lib/ledstrip/**, lib/ledfx/**, apps/user/leds/**, apps/user/settings/**, sdk/ui/**, kernel/duneos_kernel/include/duneos/ledstrip.h, kernel/duneos_kernel/src/drivers/led/**, kernel/duneos_kernel/src/drivers/input/drv_input.c, kernel/duneos_kernel/src/drivers/input/drv_input_priv.h, kernel/duneos_kernel/src/power/screen_power.c, kernel/duneos_kernel/src/power/screen_power.h, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/board_facts.py, sdk/led/**, apps/user/launcher/**, apps/user/launcher_core/**, apps/user/settings/**, apps/user/ledbench/**, arch/xtensa_esp32s3/hal/hal_ledstrip.c, kernel/duneos_kernel/include/duneos/hal_ledstrip.h, tests/host/Makefile, tests/host/.gitignore, tests/host/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, docs/adr/**, mkdocs.yml, ROADMAP.md, project/roadmap/**, CHANGELOG.md, CLAUDE.md, .knowledge/** (commit hook only)
Depends on: LED-01 (code on `main`: `/dev/ledstrip0`, ADR 077, `sdk/led`). LED-01's own board runs (AC27/AC28) may still be open; the T-Embed strip's pin, count and order are proved on the bench by this spec's AC17 if LED-01's AC28 has not run yet.
Delivered when: the verifier approves AC1-AC16 and AC18-AC21. Before merge, the headless board script of AC16 passes on the T-Embed (`--usb 3-4`) and the CardPuter step of AC16 passes on the CardPuter (`--usb 3-2`); both kernels link the changed strip driver (LEG-37). The owner's visual checks (AC17) may still be pending at merge; if so they are listed in ROADMAP.md §6 "Pending board runs".
Verified: factory-run-20261220-203800

Not in scope: `kernel/duneos_kernel/include/duneos/abi.h` and `kernel/duneos_kernel/src/symbols.c` (no ABI bump, AC7), every bspgen/boardgen output (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`, `_board.h`), `dependencies.lock`, `boards/m5stack-cardputer/**` and every other `boards/<name>/**` except the T-Embed, `kernel/duneos_kernel/src/drivers/audio/**`, `arch/riscv32/**`, the GPIO15 rail handling in `kernel/duneos_boot/**`.

# SPEC — LED-RING-01: the T-Embed's LED ring follows the rotary encoder

## Context

**The need.** Owner, 2026-12-20: on the LilyGO T-Embed CC1101 the 8 WS2812 form a ring around the rotary encoder. Turning the knob should light the ring (a lit pixel or comet that follows the rotation and fades, a flash on press), portably.

**What exists on `origin/main` (9d9e1a7e):**
- **The strip.** `boards/lilygo-t-embed-cc1101/board.yaml:243-249` declares `leds: [{id: status, pin: 14, type: ws2812, size: 8, max_ma: 200}]`. Power comes from the switched VCC3V3 rail (`pwr_enable_pin: 15`, driven high by `duneos_boot`), shared with the CC1101, the IR LED/receiver and the MAX98357 amp (`board.yaml:250-251`). The CardPuter declares one WS2812 status LED on GPIO21.
- **`/dev/ledstrip0`** (`kernel/duneos_kernel/src/drivers/led/drv_ledstrip.c`, `include/duneos/ledstrip.h`, ADR 077): single opener (`strip_open` ignores `flags`; a second open gets `EBUSY`); the RMT channel is claimed at `open()` and released at `close()` after one black frame, nothing at boot; every frame goes through `emit()` (`max_brightness`, then the `max_ma` cap of `lib/ledstrip`); static `.bss` `s_pix0`/`s_wire0` (24 B each on the T-Embed); one ioctl `LEDSTRIP_GET_INFO`, permission `DUNEOS_PERM_GPIO`. `sdk/led` has the linear-light maths, the effect engine (`led_fx.h`: `LED_FX_COMET`…, `LED_FX_STEP_MS 20`) and `led_strip_open()` (`O_WRONLY`). `apps/user/leds` and `apps/user/ledbench` hold the strip for their whole run.
- **Input.** `/dev/input/event0` (`drv_input.c`) is one shared ring with one consumer index: every `read()` consumes, so a second reader steals the foreground app's events (CLAUDE.md lesson on two readers of one fd). Every event goes through `drv_input_push_event()`; the encoder calls it from the PCNT ISR, btn_gpio and kb_iomatrix from tasks via `ioctl(INPUT_INJECT_EVENT)`. `push_event` first asks `screen_power_decide` (PWR-01, ADR 051, `power/screen_power.c`, task `duneos_pwr`): with the screen off, the waking event is swallowed. The encoder arrives as `INPUT_EV_REL`/`REL_WHEEL` ±1 per detent (`input_ioctl.h:89` "+1=CW"); `encoder.reversed` only swaps topology intents (`tools/dbt/input_map.py:209`) and `input.encoder_invert` acts only in `sdk/input`, so the raw sign is the physical direction. The knob press is the button whose intent is `VALIDATE` (pin 0).
- **uinput** is recorded as disputed (`project/roadmap/delivered.md:106`), but `INPUT_INJECT_EVENT` injects into the same path as hardware, so a turn can be simulated headless.
- **Themes and prefs.** `ui_theme_def_t.accent` is 0xRRGGBB sRGB (`sdk/ui/include/duneos/ui_themes.h:57`). Prefs are `duneos_pref_get/set` in `/data/settings/prefs` (`libdune/src/libdune_prefs.c`; keys `[a-z0-9_.]`, ≤ 31 chars). Settings (`apps/user/settings`, panels `SM_*` in `settings_model.h`) and the launcher both hold GPIO (mask 869).
- **ABI rule.** `docs/dev/abi.md:218-221`: a new ioctl on an existing node does not bump `DUNEOS_ABI_VERSION` (14).

### Design decisions (each is the default of an open question)

1. **Mechanism in the kernel, policy in userspace: a Linux-style LED trigger** (`ledtrig-input-events` + the LED-class `trigger` attribute). The kernel gains an input → ring trigger hooked into `drv_input_push_event()` after the screen-policy decision: it sees every delivered event without being a reader of `/dev/input/event0`, under every app. Userspace sets only the policy: enabled, colour, peak level.
2. **Rejected: a daemon reading `/dev/input/event0`** — it would steal the foreground app's events, hold the strip (`EBUSY` for `leds`) and an RMT block for good, and cost a slot, a stack and a pool.
3. **Rejected: an opt-in helper in `sdk/input` or the launcher** — only in apps that link it, each holding the strip and an RMT block for its run (collides with IR and sub-GHz), code in every app, and an app does not see the screen state.
4. **Ownership.** The trigger draws only while no descriptor holds the strip open for writing. A write open (`O_WRONLY`/`O_RDWR`) preempts it; its `close()` (black frame, as today) hands the strip back. A new read-only open (`O_RDONLY`) is an observer/control descriptor: it claims nothing, any number coexist, it carries the policy and test ioctls. ADR 077's single-opener rule now applies to write opens only.
5. **Geometry in `board.yaml`** under the strip entry: `ring: {around: encoder, offset: <first pixel>, direction: cw|ccw}`. bspgen emits kernel macros, boardgen app macros (the `DUNEOS_LEDSTRIP_DEV` precedent). A board with no `ring:` gets no trigger code and byte-identical generated files.
6. **Cost: RAM first, no new task.** Event-driven: dark ring = no frame, no armed timer, zero idle CPU. Frames paced at `LED_FX_STEP_MS` (≤ 50 fps) only while fading. RMT claimed when an effect starts, released after a short linger once dark.
7. **Limits in one place.** Every trigger frame goes through `emit()`.
8. **Screen.** Screen off → ring dark; the waking event (swallowed by ADR 051) lights nothing.
9. **Policy sources.** Pref `led.ring` (`"0"` off; absent or anything else on). Colour = the system theme's `accent`, decoded sRGB → linear by `sdk/led`. Level = a helper constant (Q5). The launcher applies the policy at start, settings on toggle or theme change; before that the kernel uses a documented default.
10. **The amp is never enabled.** Nothing drives the speaker amp or changes the GPIO15 rail; no sound on any board.

## Scope

- **`board.yaml` `ring:` sub-key** of a `ws2812`/`sk6812` `leds:` entry; bspgen validates it and emits kernel macros + Kconfig, boardgen emits app macros. The T-Embed declares it (offset/direction corrected after AC17).
- **A pure unit in `lib/ledstrip/`** (ADR 043), shared by kernel and host tests: ring position → pixel, detent accumulation, comet with fading tail, press flash, dark predicate. Integers only.
- **The kernel trigger** (`src/drivers/led/`): ISR-safe input hook, frame pacing and dark stop, preemption/restore on write open/close, screen-off blanking, ioctls `LEDSTRIP_SET_TRIGGER`, `LEDSTRIP_GET_TRIGGER`, `LEDSTRIP_GET_FRAME`, read-only opens.
- **`sdk/led` policy helper**: `(enabled, accent sRGB, level)` → trigger ioctl; pref string → enabled flag.
- **Launcher and settings**: the launcher calls the helper at start; settings gains a ring-light on/off row shown only on a ring board, applying at once and persisting `led.ring`, and re-applies on theme change.
- **`ledbench ring`**, a headless test subcommand, and `tests/board/ledring.yaml`.
- **Docs**: new **ADR 081** (080 is reserved for the in-flight per-app data directories spec) + ADR 077 addendum, `docs/dev/sdk/led.md`, the `leds:` reference in `docs/dev/adding-a-board.md`, `docs/user/led-strip.md`, the ioctl table in `docs/dev/abi.md`, ROADMAP (`project/roadmap/apps.md` row, §6 pending runs), CHANGELOG.
- **Builder rules.** Commit (or `git add`) before any test that reads the index; never `git commit --amend`. Scratch worktrees only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`, never `/tmp`, and left in place and named in the hand-back: the orchestrator removes them (an agent's `git worktree remove` is refused by the harness guard and stops the run). Board runs are the orchestrator's.

## Acceptance criteria

- [ ] AC1 — **Geometry validation.** `tools/dbt/tests/test_bspgen_led_ring.py` builds `board.yaml` variants in `tmp_path`. It accepts `ring: {around: encoder, offset: 0..size-1, direction: cw|ccw}` (`offset` defaults to 0, `direction` to `cw`) and refuses, with a message naming the key: `ring:` on a `type: gpio` LED; `around:` other than `encoder`; `ring:` on a board without `encoder:`; `offset` outside `[0, size)` or not an integer; an unknown `direction`; an unknown key under `ring:`; `size` < 2; two strips with `ring:` around the same encoder.
- [ ] AC2 — **Emission.** The T-Embed outputs, regenerated into `tmp_path` with the `regenerated_root` fixture: `board_config.h` defines the strip-0 ring flag, offset and direction; `sdkconfig.board` enables the trigger Kconfig option; `_board.h` exposes ring presence, offset and direction to apps. No test reads a gitignored file; the root `conftest.py` guard passes.
- [ ] AC3 — **Byte identity without a ring.** For every board without `ring:` (CardPuter included), the four bspgen outputs and `_board.h` are byte-identical to the generators of `origin/main`, with no ring macro and no trigger Kconfig line. The pytest compares against generators run from the git index; the PR reports the diff.
- [ ] AC4 — **Effect maths, pure.** `tests/host/test_ledring.c`, added to `TESTS` before the `all:` rule of `tests/host/Makefile`, passes:
  - **Mapping**: for `size` in {2, 8, 12, 16}, both directions, every `offset`, head positions over −3..+3 full turns: pixel = `(offset ± head) mod size`, never negative.
  - **Direction**: +1 detents move the head to increasing indices under `cw`, decreasing under `ccw`.
  - **Comet**: at age 0 the head equals the level exactly per channel; tail pixels strictly ordered by distance, each ≤ the head; no pixel above level × colour.
  - **Fade**: each pixel non-increasing in age, exactly 0 at and after `fade_ms`, independent of the frame interval (5, 20 and 33 ms steps agree at common timestamps).
  - **Press flash**: every pixel at the level at t=0, 0 at `flash_ms`; with a comet, each channel is the max of both.
  - **Dark predicate**: true exactly when every pixel is 0 and no effect is pending.
  - No `float`/`double` in `lib/ledstrip/` (grep). The kernel calls this unit and does not reimplement it (review).
- [ ] AC5 — **Hook placement and context** (review, plus a stubbed host test where feasible). The hook runs in `drv_input_push_event()` after `screen_power_decide()`, only for delivered events; a swallowed event changes nothing. In ISR context it only updates state under the existing spinlock and signals the renderer: grep of the hook shows none of `duneos_hal_ledstrip_`, `malloc`, `osal_mutex_lock`, `klog_`. Only `REL_WHEEL` and the press of the `VALIDATE` key trigger an effect. The hook runs independently of the app-ring enqueue, so a full `/dev/input/event0` ring does not stop the light (documented in ADR 081).
- [ ] AC6 — **Ownership.** Checked by `ledbench` lines in AC16 and by review: with the trigger animating, an `O_WRONLY` open succeeds (never `EBUSY` because of the trigger) and the trigger sends no frame until `close()`; a second `O_WRONLY` is still `EBUSY` (LED-01's `ledbench busy` still passes); after `close()` the next event lights the ring; `O_RDONLY` opens claim no RMT channel, at least 4 coexist, `write()` on one fails with `EBADF`; `LEDSTRIP_GET_INFO` answers on both kinds. `tests/host/test_fs_perm.c` `test_dev_nodes` is unchanged and passes.
- [ ] AC7 — **ioctls, no ABI bump.** `ledstrip.h` defines `LEDSTRIP_SET_TRIGGER`, `LEDSTRIP_GET_TRIGGER`, `LEDSTRIP_GET_FRAME` with fixed-size structs guarded by `_Static_assert`. The trigger struct carries mode (none|input), linear R,G,B, peak level and a read-only frame counter. `GET_FRAME` returns the last frame sent (R,G,B, after limits). `SET_TRIGGER` mode input on a strip without a ring → `ENOTSUP`; unknown mode → `EINVAL`; bad pointer → `EFAULT` (`duneos_supervisor_check_app_writable_ptr`). `docs/dev/abi.md` gains the three rows. `abi.h` and `symbols.c` unchanged; `DUNEOS_ABI_VERSION` stays 14.
- [ ] AC8 — **Power limits.** Host: full-level flash + comet on 8 px through `lib/ledstrip`'s cap with `max_ma` 200 → estimate ≤ 200 mA. Board: `ledbench ring` prints `ledring cap est_ma=<a> max_ma=<b>` with a ≤ b after an injected flash. Review: trigger frames go only through `emit()`.
- [ ] AC9 — **Dark with the screen.** Screen off → a lit ring is blanked within one tick (≤ 250 ms + one frame); no frame while off; the waking event lights nothing. Checked by the AC16 step that sets `INPUT_SET_SCREEN_OFF_S` to 2 and restores the previous value.
- [ ] AC10 — **No idle cost, bounded rate.** No input for 2 s → the frame counter read 2 s apart is unchanged, and no trigger OSAL timer is armed (review). Continuous injected turns for 1 s → counter grows by ≤ 52. Dark and RMT released ≤ `fade_ms` + linger + 100 ms after the last event. No new FreeRTOS task (`ps` list identical with and without the feature).
- [ ] AC11 — **Policy helper.** `tests/host/test_led_ring_policy.c` (in `TESTS`): pref `"0"` → mode none; absent, empty, `"1"`, anything else → input; accent → linear colour identical to `sdk/led`'s sRGB decode for 16 sample colours incl. black and white; on a strip without a ring → `-ENOTSUP` and nothing else. The launcher calls it once at start; settings on toggle and on theme change (review).
- [ ] AC12 — **Setting.** A ring-light on/off row, visible only when `_board.h` declares a ring (`settings_model` host test: visible on a ring board, hidden otherwise). Toggling persists `led.ring` (`"0"`/`"1"`) and applies at once. No new permission bit.
- [ ] AC13 — **RAM, measured** (owner's top priority; figures in the PR and in `led.md`'s table). T-Embed kernel: trigger `.bss` + `.data` ≤ 256 B (`xtensa-esp32s3-elf-size -A` on the trigger objects); heap taken at init ≤ 128 B (`free` at boot, two images). CardPuter kernel: `nm` shows no trigger symbol; `.bss` + `.data` grows ≤ 16 B over `origin/main`. Apps: `.text` + `.rodata` growth ≤ 1024 B for the launcher and for settings. Board leak check: after 200 injected events and a settle, internal `free` within 256 B.
- [ ] AC14 — **No amp, no sound.** The diff touches nothing under `drivers/audio/`, no speaker/amp key of `board.yaml`, adds no write to GPIO15 (grep); no AC step opens `/dev/dsp`.
- [ ] AC15 — **Build and gates.** `python3 tools/dbt.py flash kernel --build-only` with no new warning on the T-Embed and the CardPuter; `python3 tools/dbt.py buildall`; `python3 tools/dbt.py test`; the CI pytest `FLOOR` raised by the new case count. New tests enter through `dbt.cli.main()` with `PYTHONPATH=tools` and read tracked content from the git index.
- [ ] AC16 — **Headless board run.**
  - T-Embed: `python3 tools/dbt.py shell script tests/board/ledring.yaml --usb 3-4 --log run.log` passes. `ledbench` (on the `*-full` profile) gains `INPUT` for `INPUT_INJECT_EVENT`; `ledbench ring` prints `ledring geometry size=8 offset=<o> dir=<cw|ccw>`; after 3 injected +1 turns `ledring head=<h> lit=<k>` with h = (o+3) mod 8 under cw; after 3 −1 turns h back to o; `ledring dark=1` after the fade; `ledring idle frames_delta=0`; `ledring rate frames=<n>` with n ≤ 52; `ledring preempt ok`; `ledring screenoff dark=1`; `ledring cap …`. It injects no `VALIDATE` press (it would launch an app); injected turns net to zero. `free` before and after, delta ≤ 256 B. The final `klog` shows no `W`/`E` line tagged `duneos/ledstrip`, `duneos/input` or `duneos/power`.
  - CardPuter (`--usb 3-2`): `tests/board/ledstrip.yaml` still passes; `run ledbench ring` prints `ledring absent` and exits 0.
- [ ] AC17 — **Owner visual checks**, one short T-Embed session, recorded in ROADMAP.md §6: the head moves with the knob both ways; it starts under the knob's reference (else fix `offset`/`direction` in `board.yaml`, re-run bspgen); a press flashes the ring; the colour follows a theme change; toggle off keeps it dark; dark once the screen is off; the `leds` demo takes the strip and the ring reacts again after leaving it; no sound at any point.
- [ ] AC18 — **Docs.** New `docs/adr/081-led-triggers-input-ring.md` (mechanism/policy split, rejected alternatives, cost figures) with a row in `docs/adr/README.md`; ADR 077 addendum (write opens single, read-only opens observers); `docs/dev/sdk/led.md` (ioctls, helper, RAM table); `docs/dev/adding-a-board.md` (`ring:` keys); `docs/user/led-strip.md` (what the ring does, the setting); `docs/dev/abi.md` (AC7 rows). `test_wiki_is_product_docs.py` passes. `project/roadmap/apps.md` row, ROADMAP.md §6 pending run, `CHANGELOG.md` `Added` entry; any ADR count CLAUDE.md states updated.
- [ ] AC19 — **Conventions** (review). C17, `int` 0 / -errno (ADR 001). No `select() <= 0` spin and no `usleep` polling loop. Every renderer wait bounded (the HAL send timeout as today). An RMT claim failure when an effect starts skips the effect with at most one debug-level log line, never a `klog_w` per event.
- [ ] AC20 — **Fuzz.** The AC4 host test feeds 10⁶ random events (fixed seed) into the pure unit with `size` 8: no index leaves `[0, size)`, the head accumulator never overflows (wraps modulo the ring), the dark predicate becomes true within `fade_ms` after the last event.

- [ ] AC21 — **LED-01's T-Embed frame-rate miss.** The LED-01 board run of 2026-12-20 (origin/main 9d9e1a7e, `tests/board/ledstrip.yaml`) passed 30 of 31 steps on the T-Embed and 31 of 31 on the CardPuter. The one failure: `ledbench frames 200` gave 480.9 fps on the T-Embed's 8 px against the ≥ 500 band (CardPuter, 1 px: 1920.2). The wire time of 8 px plus the reset is about 0.52 ms, so the loss is per-frame overhead in the driver, the HAL or `ledbench`. Measure where a frame's time goes (`emit()`, the cap, the RMT send and wait, the copy), then either remove the overhead, which also bounds the trigger's render cost, or show with figures that the band is wrong and correct it in LED-01's script and `led.md` with the reason. AC16's T-Embed run then includes a passing `tests/board/ledstrip.yaml`. The other measured figures of that run go into the benchmark table of `docs/dev/sdk/led.md`, replacing "not yet measured":
  - capped 60.4 fps on both boards;
  - cap `est_ma=199 max_ma=200` on the T-Embed and `est_ma=43 max_ma=100` on the CardPuter;
  - EBUSY on both;
  - T-Embed ns_per_px: scale8 250, blend_rgb8 971, blend_rgb16 3047, oklab 36652, hsv8 rainbow 783, hsv16 572, palette16 3094, palette16_get16 3163, noise8_2d 6587, output 1232; fx solid 216, breathe 246, blink 218, rainbow 233, rainbow_cycle 584, wipe 252, theater_chase 278;
  - CardPuter ns_per_px within 5% of the T-Embed's (oklab 37529, noise8_2d 6879, output 1265).

## Amendment A — rich effects with theme palettes (owner, 2026-12-20; supersedes the items it names)

The owner rejected the first draft: "a whole library to get one single-colour dot? No gradients with the theme colours, nothing?" `sdk/led` already has the engine: 17 effects (`led_fx.h`: solid, breathe, rainbow, rainbow_cycle, wipe, theater_chase, scanner, comet, twinkle, sparkle, fire, meteor, gradient, palette_flow, level, status…), the 16-entry palettes (`led_palette16_t`, `led_palette16_from_stops`), the OKLab/HSV gradients and the FastLED built-in palettes (rainbow, party, ocean, forest, cloud, lava, heat). The ring must use all of it, not a bespoke one-colour comet. The mechanism of the base spec stays: the kernel input trigger, the ownership by write opens, observer opens, the screen blanking, the RMT lifetime, no new task, no amp. What changes is what the trigger draws, and the policy.

**A1 — One engine, shared, not reimplemented.**
- The pure parts of `sdk/led` move to `lib/ledfx/` (ADR 043 pattern, like `lib/elf` and `lib/st7789`):
  - colour, blend, gradient, palettes, maths, tables, noise and the `led_fx` effects;
  - with their host tests and `NOTICE.md` (FastLED, MIT).
- The kernel trigger compiles them in place, only when a board declares a ring (Kconfig).
- `sdk/led` keeps its public headers and API, and compiles the same sources into each app. Apps stay statically linked: no shared library, no new export.
- `led_strip.c`/`led_output.c` (app-side I/O) stay in `sdk/led`.
- The effect code is kernel `.text` in flash (XIP), so a richer effect set costs flash, not RAM. Report the kernel `.text` growth on the T-Embed, and that the CardPuter (no ring) links none of it.
- The base spec's "pure unit in `lib/ledstrip/`" keeps only the ring geometry, the detent/velocity accumulator and the dark predicate. It renders through `lib/ledfx`.

**A2 — Ring modes, each driven by the knob** (the pure unit maps knob state onto `led_fx_params_t` and the frame):
1. **comet**: the head follows the knob. The tail is a gradient through the palette, not one colour. Its length and brightness grow with turn velocity (detents per 100 ms).
2. **palette wheel**: the palette is laid around the ring and rotated by the knob, one detent = one pixel of rotation. It fades out after the linger.
3. **gauge**: an arc grows or shrinks with the turns, like a volume ring, coloured along the palette. It saturates at full or empty, and fades out after the linger.
4. **rainbow spin**: the rainbow's phase follows the knob, and its brightness rises with velocity.
5. **ambient**: any `led_fx` effect runs continuously while the screen is on (breathe, palette_flow, fire, twinkle, …). The knob shifts its phase or hue, and a press bursts it. This is the only mode with an idle cost. It is off unless chosen. The screen-off blanking applies, and AC10's idle check runs with ambient off.
- **press, in every mode**: a ripple from the head outward in the palette's contrasting entry. It replaces the flat white flash.
- **Default mode**: comet with the theme palette.

**A3 — Palettes.**
- `theme` (default): built from the current theme record, through `led_palette16_from_stops` in OKLab. The stops are `accent`, `vif` and the `cat[]` category colours, in theme order, skipping entries too dark to show on an LED (a documented luminance floor). The base spec's "colour = accent" is superseded.
- The built-in FastLED palettes: rainbow, party, ocean, forest, cloud, lava, heat.
- `custom`: 2-4 stops from a pref.
- Changing theme recomputes the theme palette. dbt generates the theme palette table at build time (`board_facts.py`, the `led_palette16_from_stops` maths on integers) and the kernel looks it up from a theme index sent by the launcher and Settings, which carry no colour code (Amendments B2, C).

**A4 — ioctl.** `LEDSTRIP_SET_TRIGGER`'s struct (base AC7) carries:
- mode (none|comet|wheel|gauge|rainbow|ambient);
- the `led_fx_id_t` for ambient;
- speed, intensity and peak level;
- the 16-entry palette;
- the frame counter (read-only).

It stays fixed-size with a `_Static_assert`, and there is still no ABI bump. Unknown mode or effect → `EINVAL`.

**A5 — Settings: an "LED ring" panel** (supersedes the base spec's single on/off row and Q12).
- The panel holds: on/off, mode, palette (theme, the built-ins, custom), brightness (bounded by `max_ma`), and the ambient effect when mode is ambient.
- The ring previews live while you browse the panel.
- Prefs: `led.ring` (on/off, absent → on), `led.ring.mode`, `led.ring.palette`, `led.ring.level`, `led.ring.fx`, `led.ring.stops`. All are `[a-z0-9_.]` and at most 31 characters.
- It is shown only on a ring board, and is a host-tested `settings_model` panel.
- It goes through `sdk/ui` and the theme, like every settings panel.

**A6 — Budgets** (supersede AC13's first line).
- T-Embed: the trigger's static `.bss` + `.data` is at most 512 B (palette 96 B + fx state for 8 px from `led_fx_state_size` + bookkeeping). Heap at init is at most 128 B.
- The other AC13 lines stay (CardPuter: no trigger symbol and at most 16 B; apps at most 1024 B each, settings at most 3072 B for the panel; leak check).
- The render cost per frame, in µs for 8 px, is measured for each mode on the board and kept under 2 ms.

**A7 — Tests** (extend AC4, AC11, AC16, AC17).
- Host:
  - each mode's knob → frame mapping (head, rotation, gauge saturation, velocity → tail length);
  - the theme → palette builder for every theme of `themes.bin` (deterministic; the luminance floor is applied; at least 2 distinct stops);
  - the `lib/ledfx` move keeps every existing `sdk/led` host test green and byte-identical outputs (compare against `origin/main`'s results for the same inputs).
- AC16: `ledbench ring` cycles every mode with injected turns and prints `ledring mode=<m> frames=<n> render_us=<u>`. It also prints the frame checksum of a fixed injected sequence for each mode, compared with the host unit's result for the same sequence.
- AC17 (owner, visual): each mode and palette looks right, the theme palette follows a theme change, the press ripple, and the panel's live preview.

Q5 and Q11 are superseded by A2/A3. Q12 is superseded by A5.

## Amendment B (orchestrator, 2026-12-20, after the third round stopped on scope)

- **B1 — Scope.** `kernel/duneos_kernel/include/duneos/hal_ledstrip.h` joins the Files scope, for the per-stage timing of the frame path. `arch/xtensa_esp32s3/hal/hal_ledstrip.c` was already in it.
- **B2 — The settings budget stays at 3072 B.**
  - Theme palettes are built into a table at build time by dbt, from `themes.bin`'s source, with the same `led_palette16_from_stops` maths run on the host. Settings and the launcher then link no colour engine.
  - A host test checks the table against the `lib/ledfx` builder, for every theme, to the byte.
  - The custom palette (2-4 stops) is resolved in settings only if it fits the budget; if it does not, it is dropped from this spec and the PR says so.
- **B3 — Default colour.** With no saved ring config, the kernel default is the default theme's palette from the B2 table, not white. The launcher pushes the current theme's palette at start, as already specified.
- **B4 — Builds of the other boards.** The CardPuter kernel build (AC15) is done in a scratch copy under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/` with its own `.duneos_board` (`git worktree add --detach` of the branch head, then `git submodule update --init`), never by editing this worktree's `.duneos_board`. Leave the copy in place and name it in the hand-back.
- **B5 — AC21 is split.**
  - **In the cycle:** `ledbench frames` prints per-stage times for each frame (`emit` and the cap, the copy, the RMT send and the wait, the bench loop), and host tests cover the formatter.
  - **On the board (orchestrator, AC16's T-Embed run):** the figures that settle the cause, and then either the overhead fix or the band change.
  - The 500 fps band in `tests/board/ledstrip.yaml` is not lowered without those board figures. Revert any change to it made on a guess.
- **B6 — Round 3's uncommitted edits** are kept as a starting point and verified like the rest.

## Out of scope

- Hand-edited generated files; an ABI bump, `abi.h`, `symbols.c`.
- A ring or degraded effect on the CardPuter's status LED or any other board (Q3).
- uinput or any new injection mechanism.
- Changing what the screen policy swallows, or ADR 051's semantics.
- Blanking a strip an app holds while the screen is off (Q6).
- The M5Bala/M5Stack Core SK6812 (LED-02).
- Audio, the speaker amp, the GPIO15 rail; the `leds` demo's behaviour.

## Risks

- **ISR context.** The encoder pushes from the PCNT ISR; a HAL call, allocation or mutex in the hook would panic or deadlock (AC5).
- **RMT allocation churn.** Claim/release per effect runs `rmt_new_tx_channel`/`del`, which allocate: heap churn on a board tight with WiFi up (SUP-03 lesson). The linger (Q8) and AC13's leak check bound it; fallback: hold the channel while the trigger is enabled, at the price of IR + sub-GHz + strip no longer fitting the S3's 4 TX blocks together.
- **RMT contention.** A claim failure degrades to "no light", never an error storm or a slowed input path.
- **Renderer context.** A software-timer callback blocking in an RMT send (~0.3 ms for 8 px, bounded by `send_timeout_ms`) delays other OSAL timers; the timer service stack must hold the call depth (LEG-37: run on the board).
- **Unproved physical facts.** "+1=CW" on this knob, pixel 0's position, LED-01's pin and count are settled only by AC17; a wrong default is a `board.yaml` edit.
- **Shared rail current.** `max_ma` 200 stays the budget; the default level keeps a full flash well below it.
- **ADR 077 contract change.** A third-party app relying on `O_RDONLY` → `EBUSY` behaves differently; no in-tree app opens read-only.
- **Injected test events reach the foreground app.** The carousel scrolls during AC16; the script nets to zero and injects no press.

## Open questions (defaults taken)

- Q1 — Renderer: an OSAL one-shot software timer re-armed per frame while not dark (default; no new task), the `duneos_pwr` task, or a new task (~2 KiB stack).
- Q2 — Head step: one pixel per detent (default) vs a `ring.detents_per_turn` key (addable later).
- Q3 — Boards without a ring: nothing (default; a status LED blinking per key would fight its role, and AC3 keeps them byte-identical).
- Q4 — Which press flashes: the `VALIDATE` key, press only (default).
- Q5 — Level 64/255 linear, head + 2-pixel tail, `fade_ms` 600, `flash_ms` 250, kernel default colour neutral white until the launcher applies the theme (default; constants documented in `led.md`, retunable after AC17).
- Q6 — Strip held by an app while the screen turns off: left alone (default; the app's frames are its policy).
- Q7 — Geometry for apps: boardgen macros (default) vs a `LEDSTRIP_GET_GEOMETRY` ioctl; `ledbench ring` cross-checks macros against the kernel.
- Q8 — RMT lifetime: claimed at effect start, released 1000 ms after dark (default; fallback in Risks).
- Q9 — T-Embed `offset: 0`, `direction: cw` until AC17 (default).
- Q10 — New ADR 081 for the trigger plus an ADR 077 addendum (default).
- Q11 — One effect (comet + press flash) (default); the mode field leaves room for more.
- Q12 — Setting row in the Display panel, shown only with a ring (default).
- Q13 — `led.ring` absent → on (default; the owner asked for it and the board declares the ring).

**Amendment C (orchestrator, 2026-12-20).**
- Never bring back an older version of a file with a git revert command: the harness treats it as work destruction and ends the run. Write the old content back with an edit instead. `tests/board/ledstrip.yaml` already matches `daace2ed`.
- Round 2's work (`e1da2e1d`, `19f9cc38`) stands.
- Before the hand-back, re-run the T-Embed kernel build and `buildall`.
- A3 is amended: dbt generates the theme palette table and the kernel looks it up. The orchestrator accepts this as long as the launcher and Settings carry no colour code (measured +934 B and +2468 B). Update the spec wording, ADR 081 and the docs so they describe this design.
