Status: APPROVED (orchestrator, under the owner's autonomy mandate of 2026-12-20; drafted by factory-planner)
Blocking questions: none
Priority: 2
Files scope: specs/SPEC-led-01-addressable-leds.md, lib/ledstrip/**, kernel/duneos_kernel/include/duneos/hal_ledstrip.h, kernel/duneos_kernel/include/duneos/ledstrip.h, kernel/duneos_kernel/src/drivers/led/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/src/fs_perm.c, arch/xtensa_esp32s3/hal/hal_ledstrip.c, arch/xtensa_esp32s3/arch.cmake, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, tools/duneos-bspgen.py, tools/dbt/boardgen.py, tools/dbt/board_facts.py, tools/dbt/capabilities.py, tools/dbt/magic.py, sdk/led/**, apps/user/leds/**, apps/user/ledbench/**, profiles/cardputer-full/**, profiles/t-embed-full/**, tests/host/Makefile, tests/host/.gitignore, tests/host/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, docs/adr/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, project/legacy-audit.md, .knowledge/** (commit hook only)
Depends on: none
Delivered when: the verifier approves, and the headless board script of AC27 passes on the CardPuter (`--usb 3-2`) and on the T-Embed (`--usb 3-4`) before merge (LEG-37: both kernels link new code). The owner's visual checks (AC28) may be pending at merge, then listed in ROADMAP.md §6 "Pending board runs".
Verified: factory-run-20261220-021634

Not in scope: `kernel/duneos_kernel/include/duneos/abi.h`, `kernel/duneos_kernel/src/symbols.c`, `boards/m5stack-core/**` (LED-02), `apps/user/bala/**`, `dependencies.lock`, every bspgen/boardgen output, every other `boards/<name>/**`, `arch/riscv32/**`, `arch/xtensa_esp32s3/hal/hal_ir.c`.

# SPEC — LED-01: addressable RGB LEDs (WS2812 / SK6812): a kernel strip device and a colour-maths SDK

## Context

The owner asked for "something nice with the WS2812s, and an SDK with helpers like WLED and lib8tion (FastLED) offer, and better where we can". Their rules:
- when the SDK lacks something, enrich the SDK rather than an app;
- apps are statically linked;
- RAM is the priority (no PSRAM on the CardPuter);
- no sound on boards;
- never hand-edit generated files.

**The core of this spec is a colour-maths toolkit** that makes gradients and the like easy. Effects are thin compositions of it. "Better than lib8tion" is proven by the tests and the measured numbers below, not claimed.

What exists on `origin/main`:
- **`leds:` in `board.yaml`, with no consumer.**
  - T-Embed: 8× `ws2812` on GPIO14 (`boards/lilygo-t-embed-cc1101/board.yaml:243-248`). The strip sits behind the switched 3V3 rail `pwr_enable_pin: 15`, which `duneos_boot.c` already drives high. `ROADMAP.md:977` still says "verify the pin".
  - CardPuter: one `ws2812` on GPIO21 (`board.yaml:187-191`).
  - The DevKit/C3/P4 boards declare `type: gpio` LEDs.
  - `tools/duneos-bspgen.py:1616-1626` only emits `DUNEOS_LED_<ID>_PIN/_ACTIVE_HIGH/_WS2812`, which nothing reads. The keys are documented at `duneos-bspgen.py:147-151` and `docs/dev/adding-a-board.md:220`.
- **RMT is already shared through a HAL.** `hal_ir.h` + `arch/xtensa_esp32s3/hal/hal_ir.c` own up to 2 RX channels and 2 TX channels (IR TX, sub-GHz TX). Each is claimed at `open()` and released at `close()`. Both TX channels use `mem_block_symbols = 64`.
- **RMT capacity, ESP-IDF v6.0.1** (`soc_caps.h`, `rmt_ll.h`):

  | Chip | TX | RX | Symbols per channel |
  |---|---|---|---|
  | S3 | 4 | 4 | 48 |
  | P4 | 4 | 4 | 48 |
  | C3 | 2 | 2 | 48 |
  | ESP32 | 8, each TX or RX | — | 64 |

  On the S3 a 64-symbol TX channel takes two blocks, so IR TX and sub-GHz TX held together use all four TX blocks.
- **Arch.** `arch/xtensa_esp32s3/arch.cmake` also serves the plain ESP32. It adds `hal_ir.c` under `CONFIG_DUNEOS_DRV_IR` and has `esp_driver_rmt` in REQUIRES.
- **Permissions.** `fs_perm.c` `dev_node_perm()` is fail-closed (`lirc<digits>` → `DUNEOS_PERM_GPIO`). The node table lives in ADR 047; `tests/host/test_fs_perm.c` `test_dev_nodes`; `test_devfs_rows.py` fails a node without a row.
- **ABI.** Version 11. Permission bits go up to bit 13. `write()`/`ioctl()` go through the VFS, not the export table.
- **No Linux model.** Linux has no userspace character device for addressable strips, so ADR 019 treats this node as a named DuneOS invention.
- **Plumbing:**
  - drivers self-register with `DUNEOS_DRIVER_REGISTER` (CLAUDE.md "Adding a new kernel driver", steps 1-6);
  - app capabilities are markers in `capabilities.py` (`ir_tx` precedent);
  - boardgen emits app-side device paths;
  - pure units shared by kernel and apps live in `lib/` (ADR 043, `lib/st7789`);
  - host suites go in `tests/host/Makefile` `TESTS`;
  - the CI pytest `FLOOR` is in `ci.yml`.
- **Licensing:**
  - FastLED (lib8tion, Fire2012, palette data) is MIT: reimplementing it is allowed, and the MIT notice comes with any carried-over data or substantial structure.
  - **WLED is EUPL-1.2 (copyleft): no WLED code, table or palette may be copied.** WLED-like effects are reimplemented from behaviour descriptions only.
  - OKLab (Björn Ottosson) is public-domain/MIT reference maths.

### Design decisions (the defaults of the open questions)

1. **One node per declared strip, `/dev/ledstrip<N>`**, numbered in the declaration order of the `ws2812`/`sk6812` entries.
   - `write()` takes packed **R,G,B triplets in linear-light PWM units** (0 = off, 255 = full duty), always R,G,B. The kernel reorders them to the wire order.
   - `ioctl(LEDSTRIP_GET_INFO)` returns the count, chip, wire order, `max_brightness`, `max_ma`, and the cap scale applied to the last frame.
   - Single opener: a second `open()` gives `EBUSY`. `close()` sends one black frame and releases the RMT channel.
2. **Permission `DUNEOS_PERM_GPIO`; no new bit, no ABI bump.** GPIO already lets an app drive the pin raw, so a separate bit would protect nothing.
3. **The RMT channel is claimed at `open()`** with one memory block (48 symbols on S3/P4/C3, 64 on ESP32), refilled by the encoder. Nothing is claimed at boot.
4. **The kernel enforces the board's power limits on every frame**, through a pure unit in `lib/ledstrip/`: `max_brightness`, then a current budget `max_ma`. The current model is FastLED's power defaults: 16/11/15 mA per full R/G/B channel, plus 1 mA idle per LED.
5. **The SDK works in linear light.**
   - Colours are authored in sRGB8 or HSV and decoded to 16-bit linear (`led_rgb16_t`).
   - Blending, fading and scaling happen there.
   - The output stage applies global brightness and **temporal dithering** to produce the 8-bit linear bytes the node takes.
   - An 8-bit lib8tion-style path (`led_rgb8_t`, `scale8`…) stays available.
6. **Perceptual space: OKLab/OKLCh in fixed point.** There is no float in `sdk/led/`. Every table is a committed `const` array that a host test regenerates in `double`.
7. **One naming scheme (`led_*`), pure functions over explicit buffers, no global state.**
   - Randomness takes an explicit `led_rng_t *`.
   - Animation takes `now_ms`, never a frame index. The dither frame counter is the one documented exception.

## Scope

- **`lib/ledstrip/`, a shared pure unit:**
  - per-chip bit timing at a given RMT resolution;
  - wire-order permutation;
  - `max_brightness` scaling;
  - current estimate and cap;
  - write-length acceptance.
- **Kernel:**
  - `hal_ledstrip.h` (pure C, ADR 001 errors) + `arch/xtensa_esp32s3/hal/hal_ledstrip.c` on the ESP-IDF RMT TX, for the S3 and the plain ESP32;
  - `src/drivers/led/drv_ledstrip.c`, self-registered at priority 5;
  - `config DUNEOS_DRV_LEDSTRIP` and its `sources.cmake` entry;
  - the app-facing `include/duneos/ledstrip.h` (ioctl, info struct);
  - the `fs_perm.c` row, the ADR 047 row and the `test_dev_nodes` entries.
- **Generators:**
  - bspgen validates the extended `leds:` keys (`type: gpio|ws2812|sk6812`, `size`, `order`, `max_brightness`, `max_ma`) and emits the kernel macros plus `CONFIG_DUNEOS_DRV_LEDSTRIP=y`;
  - boardgen emits `DUNEOS_LEDSTRIP_DEV`;
  - `capabilities.py` gets a `ledstrip` marker;
  - `magic.py` gets its vocabulary or allowlist entries if its gate flags them.
- **Board files:**
  - the T-Embed gains `max_ma: 200`;
  - the CardPuter keeps its entry with the default `max_ma`;
  - a correction found in AC28 (pin, count, order) goes into `board.yaml` only.
- **SDK `sdk/led/`** (pure C17, no allocation, no float, no writable static data):
  - colour types and spaces;
  - gradients and palettes;
  - interpolation, easing and waves;
  - blending and fading;
  - noise and randomness;
  - gamma, brightness, dither and the power estimate;
  - 2-D XY mapping;
  - the effect engine (segments, params, effects);
  - a thin device glue (open, info, show with a frame-rate cap);
  - `sdk/led/NOTICE.md` with the FastLED MIT notice.
- **Apps** (both added to `apps_sd` of `profiles/cardputer-full` and `profiles/t-embed-full`):
  - `apps/user/leds`: a demo using sdk/ui and its themes. It picks effect, palette, speed, intensity and brightness, previews the strip on screen and drives it.
  - `apps/user/ledbench`: headless. It measures frame rate and the cap, checks RMT coexistence, and benchmarks each function.
- **Tests:** host C suites, pytest and one board script (ACs).
- **Docs:**
  - `docs/dev/sdk/led.md`: formulas, error bounds, one example per family, the lib8tion → `led_*` porting table, the benchmark table;
  - the `leds:` keys in `adding-a-board.md`;
  - a user page for the demo, in the `mkdocs.yml` nav;
  - a new ADR, plus the ADR 019 rollout row and the ADR 047 row;
  - `ROADMAP.md` (replace `:977`, record LED-02), `CHANGELOG.md`, the CLAUDE.md structure and driver lists, `project/port-inventory.md`.
- **Builder rules:**
  - never `git commit --amend`;
  - commit or `git add` before any gate that reads the git index;
  - `docs/` is product documentation;
  - no sound;
  - never read or print WiFi credential files.

## Acceptance criteria

### Board description and generators
- [ ] AC1 — **`leds:` validation.** `tools/dbt/tests/test_bspgen_leds.py` builds `board.yaml` variants in `tmp_path`.
  - bspgen rejects each of these, naming the key:
    - a `type` outside `gpio|ws2812|sk6812`;
    - a `size` that is not an integer 1..512, or a `size` on `gpio`;
    - an `order` outside `grb|rgb|brg|rbg|gbr|bgr`;
    - a `max_brightness` outside 1..255;
    - a `max_ma` below 1 or not an integer;
    - `active_high: false` on a `ws2812`/`sk6812`;
    - an rgbw-like type or order;
    - a pin already claimed by another block;
    - a duplicate `id`.
  - Every current board is still accepted.
- [ ] AC2 — **Emission.** The CardPuter and T-Embed outputs are regenerated into `tmp_path` (`regenerated_root`).
  - `sdkconfig.board` has `CONFIG_DUNEOS_DRV_LEDSTRIP=y`.
  - Strip 0 is pin 21 / 1 pixel on the CardPuter, and pin 14 / 8 pixels / `max_ma` 200 on the T-Embed. The chip, the order (default `grb`) and `max_brightness` (default 255) are emitted.
  - A board without `max_ma` gets the documented default of 100.
  - A synthetic two-strip board emits two entries and a count of 2.
  - The existing `DUNEOS_LED_<ID>_*` lines are unchanged.
- [ ] AC3 — **Byte identity for strip-less boards.** For every board with no `ws2812`/`sk6812` entry, the four bspgen outputs and boardgen's `_board.h` are byte-identical to `origin/main`'s generators, and carry no strip macro, no `CONFIG_DUNEOS_DRV_LEDSTRIP` and no `DUNEOS_LEDSTRIP_DEV`. The PR reports the diff.
- [ ] AC4 — **App side.**
  - boardgen emits `DUNEOS_LEDSTRIP_DEV "/dev/ledstrip0"` exactly when the board has at least one strip.
  - The `capabilities.py` `ledstrip` marker is true only for the CardPuter and the T-Embed (pytest).
  - Building `apps/user/leds` for `esp32s3-devkitc` capability-skips it without error.

### Kernel device
- [ ] AC5 — **Bit timing (pure unit).** `tests/host/test_ledstrip_timing.c` checks the ticks at 10, 20, 40 and 80 MHz RMT resolution.
  - Every value is within ±150 ns of:
    - WS2812B: T0H 400, T1H 800, T0L 850, T1L 450 ns;
    - SK6812: T0H 300, T1H 600, T0L 900, T1L 600 ns.
  - Bit period: 1.25 µs ±600 ns (WS2812B), 1.2 µs ±300 ns (SK6812).
  - T1H − T0H ≥ 200 ns.
  - Latch: ≥ 280 µs (WS2812), ≥ 80 µs (SK6812).
  - By review: `hal_ledstrip.c` builds its encoder from these values, sends MSB first, and contains no timing literal.
- [ ] AC6 — **Frame transform and cap (pure unit).** `tests/host/test_ledstrip_frame.c`:
  - **Wire order:** the 6 orders permute R,G,B, tested exhaustively.
  - **`max_brightness`:** `(x*(s+1))>>8`, over all 65 536 pairs.
  - **Current estimate:**
    - 8 full-white pixels estimate to 344 mA, and 8 black pixels to 8 mA;
    - with `max_ma` 200, 8 full white come out in [190, 200] mA, with a cap scale below 255;
    - a frame under budget is byte-identical, with scale 255.
  - **Write lengths:**
    - `len == 0` or `len % 3 != 0` gives `-EINVAL`;
    - a write longer than the strip accepts `count` pixels and returns `3*count`;
    - a shorter write updates only `[0, len/3)`.
  - By review: `drv_ledstrip.c` calls these functions and does not reimplement them.
- [ ] AC7 — **Driver behaviour** (review plus tests).
  - Registration with `DUNEOS_DRIVER_REGISTER(5, …)` claims no RMT channel.
  - `open()` claims the channel (one memory block). A second open gives `EBUSY`.
  - An RMT allocation failure gives `-1` with `EBUSY` or `ENOMEM` and one `klog_w`, never an abort.
  - `write()` blocks until the frame and latch are sent, with a finite wait: no `portMAX_DELAY` (grep), and `-ETIMEDOUT` on a stall.
  - `close()` sends one black frame, then releases the channel.
  - `LEDSTRIP_GET_INFO` fills the info struct.
  - No IRAM-placed code allocates (`test_ram02_static_ram.py`).
  - Device node table: `fs_perm.c` maps `ledstrip<digits>` to GPIO. `test_dev_nodes` asserts `ledstrip0`/`ledstrip1` → GPIO, and that `ledstrip` and `ledstripx` are refused. `test_devfs_rows.py` passes.
  - `abi.h` is unchanged.
  - `dbt flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101 and kincony-A16.
  - `dbt port-inventory --check` passes.

### SDK colour-maths toolkit (`sdk/led/`; all host-tested and in `TESTS`)

Each function's row in `docs/dev/sdk/led.md` gives its exact definition (formula and rounding) and its maximum error against a `double` reference. A host test asserts each bound. "Exhaustive" means every input of an 8-bit domain, or every pair of an 8×8-bit domain.

- [ ] AC8 — **Hygiene.**
  - `grep -rE '\b(float|double)\b' sdk/led/*.c sdk/led/include` finds nothing.
  - `nm` of each host-compiled `sdk/led/*.o` lists no writable data symbol (`B b D d C`).
  - No `malloc`/`calloc`/`realloc`/`free`.
  - Public symbols start with `led_`, and types also end in `_t` (pytest on the index).
  - Pointers that are only read are `const`.
- [ ] AC9 — **Scaling and saturating maths.** Exhaustive tests:
  - `led_scale8(x,s) = (x*(s+1))>>8`;
  - `led_scale8_video`: non-zero inputs give a non-zero result, at most 1 above `led_scale8`;
  - `led_qadd8`/`led_qsub8`;
  - `led_scale16`/`led_scale16by8`: 10⁶ random cases plus edges;
  - `led_map8`;
  - `led_remap16` with clamp: exact endpoints, rounding ≤ 0.5 LSB.
- [ ] AC10 — **Interpolation with exact endpoints** (lib8tion's `lerp8by8` never reaches `b`).
  - `led_lerp8(a,b,f)`: f=0 → a and f=255 → b exactly; monotonic in f; error ≤ 0.5 LSB against `a+(b−a)·f/255`. Exhaustive over 256³.
  - `led_lerp16`: exact endpoints; ≤ 1 LSB over 10⁶ random cases.
- [ ] AC11 — **Easing and waves.**
  - `led_ease8_in_out_{quad,cubic,sine}`, `led_ease16_*`, `led_smoothstep16`: f(0)=0, f(max)=max, monotonic; error ≤ 1 LSB (8-bit) or ≤ 4 LSB (16-bit).
  - `led_triwave8(x) == (x<128 ? x : 255−x)*2`.
  - `led_quadwave8` and `led_cubicwave8` equal the eased triwave.
  - `led_sin8`/`led_cos8`: error ≤ 2 against 128+127.5·sin, exhaustive.
  - `led_sin16`: error ≤ 40/32767 over all 65 536 inputs (lib8tion documents about 0.8 %).
- [ ] AC12 — **Time generators (milliseconds).**
  - `led_beat16(bpm88, now_ms, phase_ms)` at 60 BPM (`60<<8`): t = 0/250/500/750/1000 ms gives 0/16384/32768/49152/0, ±1.
  - A phase of 250 ms shifts the output by 16384 ±1.
  - `led_beat8` is the high byte of `led_beat16`.
  - `led_beatsin8/16(bpm88, lo, hi, now_ms, phase_ms)`: (lo+hi)/2 ±1 at 0, hi ±1 at 250 ms, lo ±1 at 750 ms, never outside [lo, hi] over 10 s sampled every ms.
  - The doc states the behaviour at the 2³² ms wrap.
- [ ] AC13 — **HSV.**
  - `led_hsv8_to_rgb8_rainbow`:
    - hue 0 → (255,0,0), hue 96 → (0,255,0), hue 160 → (0,0,255);
    - hue 64 → R ≈ G within 2, B = 0;
    - s = 0 gives grey.
  - `led_hsv8_to_rgb8_spectrum`: hues 0/85/170 → R/G/B ±1.
  - `led_rgb8_to_hsv8` round trip: ≤ 3 per channel for every (h, 255, 255).
  - `led_hsv16_to_rgb16`:
    - consecutive hue16 values change no channel by more than 8/65535;
    - `hue16>>8` matches the 8-bit rainbow within ±1.
- [ ] AC14 — **Linear light and gamma tables.**
  - The sRGB→linear16 table (IEC 61966-2-1) and `led_gamma8` (exponent 2.8, the 8-bit path) are committed `const` arrays, regenerated in `double` by the test.
  - `led_linear16_to_srgb8(led_srgb8_to_linear16(x)) == x` for all 256 x.
  - The total `const` data of `sdk/led/` (tables plus built-in palettes) is ≤ 2048 B, measured with `xtensa-esp32s3-elf-size -A` on the `sdk/led` objects of the `ledbench` build. The figure goes in the PR and the doc.
- [ ] AC15 — **OKLab / OKLCh.**
  - `led_rgb16_to_oklab` / `led_oklab_to_rgb16` in fixed point:
    - each component within 0.005 of the `double` reference, over 4096 random colours;
    - the round trip within 2 LSB of 8-bit sRGB, over a 16³ grid.
  - **Midpoint test** (`tests/host/test_led_perceptual.c`) on blue→yellow and red→green:
    - midpoint error = |OKLab L of the midpoint − mean L of the endpoints|;
    - the OKLab-mode midpoint error is ≤ 0.015;
    - the naive sRGB-byte lerp error is ≥ 0.08;
    - both values are printed and reproduced in the doc.
- [ ] AC16 — **Gradients.**
  - `led_fill_gradient` over 2-4 colours:
    - spaces `LED_SPACE_SRGB | LINEAR | OKLAB | OKLCH | HSV`;
    - in the hue spaces, a direction `SHORTEST | LONGEST | FORWARD | BACKWARD`.
  - First and last pixels equal the stops exactly.
  - FORWARD from hue 200 to 40 passes through 0, and BACKWARD does not.
  - SHORTEST and LONGEST take opposite arcs.
  - `led_fill_rainbow(start, delta)`: pixel i has hue `start + i*delta`.
  - A linear gradient with an offset in 1/256 pixel shifts the samples and wraps.
  - Every fill writes exactly `[0, n)`: sentinels on both sides stay untouched.
- [ ] AC17 — **Palettes as data.**
  - A gradient is a stop list `led_gradient_stop_t {pos, r, g, b}`, in the 4-byte layout of the common gradient-palette arrays.
  - `led_palette16_from_stops` / `led_palette256_from_stops` compile it in a chosen space into a caller buffer.
  - `led_palette16_get(pal, index8, brightness, blend)` and `led_palette16_get16` take `LED_PAL_WRAP | LED_PAL_CLAMP`.
  - A stop at position p gives its colour at index p.
  - With CLAMP, indices 240..255 never blend toward entry 0; with WRAP they do.
  - Brightness 255 is the identity.
  - `get16` is monotonic between two entries.
  - Built-in palettes: rainbow, party, ocean, forest, cloud, lava, heat (FastLED-defined, attributed in `NOTICE.md`), plus at least two original ones, all with swatches in the doc. None comes from WLED.
- [ ] AC18 — **Blending and fading.** rgb8 and linear16 variants, exhaustive per channel for 8-bit:
  - `led_blend`, `led_nblend`;
  - `led_add_sat`, `led_sub_sat`;
  - `led_screen` = 255 − (255−a)(255−b)/255, rounded;
  - `led_multiply` = a·b/255, rounded;
  - `led_fade_to_black_by`;
  - `led_fade_light_by`: a non-zero channel stays non-zero;
  - `led_blur1d(amount)`: the sum never increases, the loss per pass is bounded and documented, and writes stay in `[0, n)`.
  - **Gamma-correct fade:**
    - a linear16 fade to 50 % gives OKLab L within 0.02 of the reference;
    - the same fade on sRGB bytes is off by ≥ 0.1;
    - both are printed.
- [ ] AC19 — **Noise and randomness.**
  - `led_rng_t` (`led_random8/16`, `led_random8_range`):
    - the same seed gives the same 10⁴ outputs, and seeds 1 and 2 differ within their first 4 outputs;
    - over 65 536 draws, each of 16 buckets is within ±10 % of 4096;
    - seed 0 is valid.
  - `led_noise8_1d/2d` and `led_noise16_1d/2d`: hash-based fixed-point gradient noise, with no permutation table.
    - Deterministic.
    - Range: min ≤ 40 and max ≥ 215 over 10⁵ samples (noise8); mean 128 ±12.
    - A 1/256 lattice step changes noise8 by ≤ 6.
    - Seeds decorrelate: correlation < 0.2.
- [ ] AC20 — **Output stage, dither, 16-bit fades.**
  - `led_output(in16, out_rgb, n, brightness16, frame)` applies global brightness, then a stateless temporal dither, a pure function of (value, pixel, frame).
  - **Exact mean:** for every v in [0, 65280] and pixel ∈ {0, 1, 7}, the sum of outputs over any 256 consecutive frames equals `(v>>8)*256 + (v & 255)`. Checked at 3 window starts.
  - **Bit-reversed sequence:** for any v whose low byte f is non-zero, the longest run of identical outputs is ≤ 512 / min(f, 256−f) + 2 frames (evenly spread; a fixed 8-frame bound is impossible: f = 1 means one bright frame in 256), and ≤ 8 for every f in 32..224 (measured 7; documented in `docs/dev/sdk/led.md`).
  - **16-bit fade:** a 10 s linear fade from full white to black at brightness 10/255, sampled at 100 fps.
    - The 16-bit pre-dither value never stays the same for more than 2 consecutive frames.
    - The equivalent 8-bit chain (`scale8` of `scale8`) stays ≥ 50 frames on one value.
    - Both maxima are printed and recorded in the doc.
  - `led_power_estimate_ma` matches `lib/ledstrip`.
- [ ] AC21 — **2-D.** `led_xy(x, y, w, h, LED_XY_SERPENTINE | LED_XY_TRANSPOSE)`:
  - is a bijection onto `[0, w·h)` for w, h in 1..16;
  - reverses odd rows when serpentine;
  - returns the documented sentinel when out of range.

### Effect engine
- [ ] AC22 — **Contract.**
  - An effect renders a segment `{start, len, reverse}` of a linear16 frame from `(now_ms, params, state)`.
    - `params`: speed, intensity, palette, up to 3 colours, seed.
    - `state`: a caller buffer sized by `led_fx_state_size(effect, len)`.
  - Several segments render into one frame.
  - `tests/host/test_led_fx.c` checks every effect, in three layouts (whole strip, an inner segment with sentinels, a reversed segment):
    - (a) determinism;
    - (b) no write outside the segment;
    - (c) stateless effects: the frame at t is the same whether stepped from 0 in 10 ms steps or rendered fresh;
    - (d) stateful effects (twinkle, sparkle, fire, meteor, level): mean luminance over [1 s, 3 s] differs by ≤ 15 % between 25 fps and 100 fps;
    - (e) periodic effects: the period at speed 255 is shorter than at speed 0.
  - By review, each effect has no table and no maths beyond `led_*` calls. Its doc row lists the primitives it composes.
- [ ] AC23 — **Effects and their known answers** (`test_led_fx.c`). Fire is a reimplementation after FastLED's Fire2012 (MIT, attributed in `NOTICE.md`). Every other effect is written from its behaviour description.

  | Effect | Known answer |
  |---|---|
  | solid | every pixel = colour 0 |
  | breathe | luminance higher at the period peak than at the trough; never below the intensity-derived floor |
  | blink | colour 0 for the `intensity/255` fraction of the period, colour 1 otherwise (±1 ms) |
  | rainbow | one shared hue, advancing with t |
  | rainbow_cycle | adjacent pixels differ in hue by the configured delta; the pattern scrolls |
  | wipe | at half the period, the first ⌊len/2⌋ pixels are colour 0, the rest colour 1 |
  | theater_chase | lit exactly where (i + step) % 3 == 0 |
  | scanner | brightest pixel at the expected position at t = 0, ¼ and ½ of the period (bounce); the trail decreases monotonically |
  | comet | head at the expected position, wrapping; monotonic trail |
  | twinkle | lit pixels take palette colours; the lit fraction follows intensity (±10 %) |
  | sparkle | colour 1 background; colour 0 flashes; flash density follows intensity |
  | fire | heat palette only; over 2 s, the mean of the first 3 pixels is above the tip's |
  | meteor | head at the expected position; the trail never exceeds the head |
  | gradient | equals `led_fill_gradient` with the same stops and offset |
  | palette_flow | the frame at t + one flow period equals the frame at t |
  | level | on 8 pixels: 32768 → exactly 4 full pixels; 36864 → 4 full and the 5th at 50 % ±2 %; the peak marker holds, then decays with time |
  | status | `ok` steady green, `busy` breathing blue, `warn` amber blinking at 1 Hz, `error` red blinking at 2 Hz (lit at 0, dark at 250 ms), `off` black; documented and overridable |

- [ ] AC24 — **Device glue and the "few lines" hook.**
  - `led_strip_open(path, &strip)` reads the info.
  - `led_strip_show(&strip, frame16, now_ms)` runs `led_output`, then writes, at most at the cap rate (default 60 fps).
  - `led_strip_close`.
  - A host test with a pipe fd: show called every 1 ms for 1 s at a 50 fps cap gives 50 ±1 writes of `3·count` bytes.
  - The doc's "status LED in a few lines" example (≤ 15 lines) is compiled and run verbatim by `tests/host/test_led_snippet.c`.

### Apps
- [ ] AC25 — **`apps/user/leds`.**
  - Manifest:
    - `heap_size` set;
    - permissions GPIO|SPI|FB|INPUT, plus FS_READ only if it reads args (implemented deviation: the manifest declares FS_READ although it reads no arguments, because libinput reads its preferences and libui its theme file);
    - `requires: {ledstrip: true}`;
    - capabilities `[display, ledstrip]`;
    - sources from `$SDK/led`, `$SDK/ui`, `$SDK/display/gfx.c` and `$SDK/input`.
  - Intents only, no `KEY_`.
  - Selectable: effect (all of AC23), palette, speed, intensity, brightness, and a "test pattern":
    - pixels 0/1/2/3 show red/green/blue/white and the rest are off;
    - on a 1-pixel strip it cycles R→G→B→W, one second each, with the name on screen.
  - An on-screen preview in the sdk/ui theme.
  - BACK exits, and closing blanks the strip.
  - Builds for the CardPuter and the T-Embed.
  - Takes the pixel count from `LEDSTRIP_GET_INFO`, never a literal.
  - Distinct MDI `icon.svg` glyph.
- [ ] AC26 — **`apps/user/ledbench`** (headless, GPIO|FS_READ, `requires: {ledstrip: true}`). Each subcommand prints machine-readable lines and exits 0:
  - `frames N` → `ledstrip frames=N fps=<x>`;
  - `capped N` → `ledstrip capped frames=N fps=<x>`;
  - `cap` (full white) → `ledstrip cap scale=<s> est_ma=<m> max_ma=<M>`;
  - `busy` → `ledstrip busy errno=EBUSY`;
  - `rmt`: holds the strip open, opens each existing `/dev/lirc*` for writing and prints `rmt <node> rc=<0|errno>`. It must not crash or reboot.
  - `math` → `bench <function> ns_per_px=<n>` for:
    - `led_scale8`;
    - `led_blend` (rgb8, linear16 and oklab);
    - `led_hsv8_to_rgb8_rainbow`, `led_hsv16_to_rgb16`;
    - `led_palette16_get`/`get16`;
    - `led_noise8_2d`, `led_output`, `led_blur1d`;
    - `fx <effect>` for every effect.

    Each is timed over ≥ 10⁵ pixel ops with `clock_gettime(CLOCK_MONOTONIC)`.

### Board, docs, gates
- [ ] AC27 — **Headless board script `tests/board/ledstrip.yaml`**, run on the CardPuter and the T-Embed with the full profile's SD apps deployed.
  - The prompt appears, and `ls /dev` lists `ledstrip0`.
  - `ledbench frames 200` reaches fps ≥ 500; `capped 120` gives 60 ±3 fps.
  - `cap` shows `est_ma ≤ max_ma`; `busy` gives EBUSY; `rmt` exits 0; `math` prints every line.
  - `free` before and after shows ≤ 256 B lost over 20 `ledbench frames 10`.
  - klog shows no alert and no `alloc failed` this boot.
  - In the PR:
    - every fx line is ≤ 3900 ns/px;
    - the `math` lines go into the doc's benchmark table, in cycles/pixel at the stated CPU clock;
    - `dbt system size` passes for cardputer-full and t-embed-full.
- [ ] AC28 — **Owner visual checks**, one short scripted session per board (no sound):
  - (a) the test pattern shows the colours named on screen, in order: wire order, and on the T-Embed pin and count;
  - (b) `breathe` at brightness 10 shows no visible flicker or stepping;
  - (c) on the T-Embed, full white at full brightness stays visibly capped, with no reset and no USB drop for 60 s;
  - (d) after BACK the strip is dark;
  - (e) fire, palette_flow and rainbow_cycle look smooth.

  A correction goes in `board.yaml`, then AC2 and AC27 are re-run.
- [ ] AC29 — **Docs.**
  - `docs/dev/sdk/led.md`, in `mkdocs.yml`, contains:
    - each function's formula and error bound;
    - one example per family;
    - the pipeline (sRGB/HSV → linear16 → dither → node);
    - the lib8tion → `led_*` table;
    - the palettes;
    - the benchmark table;
    - licensing.
  - The `leds:` keys are in `adding-a-board.md`, and there is a user page for the demo.
  - A new ADR records decisions 1-4. ADR 019 and ADR 047 gain their rows.
  - `ROADMAP.md:977` is replaced, and LED-02 is recorded.
  - `CHANGELOG.md`, CLAUDE.md and `project/port-inventory.md` are updated.
  - `sdk/led/NOTICE.md` exists.
  - `grep -ri wled sdk/ apps/user/leds apps/user/ledbench` matches only `NOTICE.md`'s licensing lines.
  - `test_wiki_is_product_docs.py` passes.
- [ ] AC30 — **Gates.**
  - `python3 tools/dbt.py test` passes.
  - The new suites are in `TESTS` and `.gitignore`.
  - `FLOOR` is raised by the new pytest count.
  - `dbt buildall` passes.
  - The three kernel builds of AC7 pass with no new warning.

## Out of scope
- **The M5 Core** (LED-02, after M5CORE-01 is on `main`): the M5Bala's SK6812 bars and the plain-ESP32 benchmark numbers.
- Balancing-app LED use.
- Other LED types and modes: RGBW, APA102/SPI LEDs, parallel/DMA multi-strip.
- Ports and other drivers:
  - a riscv32 HAL;
  - changing the `type: gpio` entries;
  - shrinking `hal_ir.c`'s TX blocks.
- ABI and exports: an `abi.h` change, a new permission bit, a `symbols.c` export.
- Persisted LED preferences and a system brightness; screen-idle or sleep coupling; boot-status LEDs.
- 2-D effects and a dbt palette command.
- Hand-editing generated files.

## Risks
- **RMT budget on the T-Embed.** IR TX and sub-GHz TX at 64 symbols take all four S3 TX blocks. Each failure must be an errno and one `klog_w`. `ledbench rmt` records the outcome, and the ADR documents it.
- **LEG-37.** Both kernels gain a registration and `.bss`, but nothing is claimed at boot. AC27 is required before merge.
- **Power.** A full-white WS2812 draws 45-60 mA, and the FastLED model may under-estimate. The `max_ma` defaults are conservative. The T-Embed's GPIO15 rail also feeds the CC1101, the IR and the amplifier.
- **Signal integrity:** 3.3 V data into 5 V LEDs, and the ±150 ns timing, are only proven by AC28. The T-Embed pin and count are unverified.
- **Pin sharing.** An app with GPIO can drive the pin while the RMT owns it. This is documented, not prevented.
- **App RAM.** Tables load into the app, hence the 2 KiB budget. Palette256 and the effect state are caller buffers.
- **OKLab cost.** The benchmark makes it visible; the 8-bit and linear paths remain.
- **Dither flicker.** It is mitigated by the bit-reversed sequence, checked by AC28(b), and switchable per call.
- **Licensing.** Only FastLED (MIT, with notice) and original or behaviour-derived work are allowed: no WLED and no cpt-city data.
- **Generator byte identity** (AC3). The pin-claim check must not newly reject a board.

## Decisions (defaults taken)
- **Q1 — Node shape.** One node per strip, `write()` of linear R,G,B triplets plus `LEDSTRIP_GET_INFO`.
- **Q2 — Permission.** The GPIO bit.
- **Q3 — On close.** Blank the strip, with a single opener, so a crashed app leaves no LED lit.
- **Q4 — Current model.** FastLED 16/11/15 mA + 1 mA idle. Default `max_ma` 100; the T-Embed gets 200.
- **Q5 — Pipeline.** sRGB8/HSV → 16-bit linear → dither → 8-bit linear PWM.
- **Q6 — Perceptual space.** OKLab/OKLCh in fixed point, with the linear and sRGB modes kept.
- **Q7 — Transfer functions.** sRGB for decoding; a 2.8 `led_gamma8` for the 8-bit path; both committed tables, regenerated by test.
- **Q8 — Noise.** Hash-based, with no table.
- **Q9 — 2-D.** `led_xy` and 2-D noise are included; 2-D effects are not.
- **Q10 — Palette tool.** No dbt command; the stop list uses the common 4-byte layout.
- **Q11 — Frame cap.** 60 fps by default, configurable per handle.
- **Q12 — Timing budget.** One hard budget: every effect, output included, ≤ 1 ms per 256 px on the S3. The rest is measured and recorded as a baseline.
- **Q13 — Latch.** 300 µs (WS2812) and 100 µs (SK6812).
- **Q14 — Plain-ESP32 benchmarks.** In LED-02.

## LED-02 (follow-up, not this spec)
- **Depends on:** LED-01 and M5CORE-01 on main.
- **Steps:**
  1. Owner bench check of the M5Bala SK6812 bars: pin (GPIO15 via M-Bus is reported for the M5GO/FIRE bottom, unverified for this unit), count (10) and order.
  2. Then the `leds:` entry for `m5stack-core`. GPIO15 is a strapping pin, so bspgen's policy must allow it explicitly.
  3. The plain-ESP32 kernel build.
  4. AC27/AC28 on `/dev/ttyUSB0`.
  5. The plain-ESP32 benchmark column.
