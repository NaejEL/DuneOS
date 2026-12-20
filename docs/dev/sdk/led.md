# LED strips and colour maths (`sdk/led`)

A board that lists a `ws2812` or `sk6812` entry in its `leds:` section has a kernel node, `/dev/ledstrip<N>`, that turns bytes into the pulse train those chips expect. `sdk/led` is the colour maths an app puts in front of it: gradients, palettes, blending, fades, noise, a small effect engine and an output stage that handles gamma and brightness.

The code is pure C17: no allocation, no floating point, no writable static data. Every function works on buffers the caller owns, randomness takes an explicit `led_rng_t`, and animation takes `now_ms` rather than a frame count. An app links only the files it calls (`sources:` in `duneos.yaml`); the constant tables of the whole directory add up to about 1.2 KiB.

An app that needs the node declares `requires: {ledstrip: true}` and `capabilities: [ledstrip]`. A board with no addressable strip skips it at build time.

## The pipeline

```
sRGB8 / HSV  ->  linear 16-bit  ->  blend, fade, scale  ->  brightness + dither  ->  8-bit linear PWM  ->  /dev/ledstrip0
  (authoring)     (led_rgb16_t)       (all in linear light)      (led_output)            (what write() takes)
```

- Colours are written in sRGB bytes or HSV (what people recognise) and decoded to 16-bit linear light, `led_rgb16_t`, where `65535` is full duty.
- Blending, fading and scaling happen in linear light. Fading to half in sRGB bytes is not half the light: see [perceptual checks](#perceptual-checks).
- `led_output()` applies the global brightness and a temporal dither, producing the bytes the node takes: linear PWM duty, `0` off, `255` full.
- The node reorders those R,G,B bytes to the strip's wire order, applies the board's `max_brightness` and its current budget `max_ma`, and sends the frame.

An 8-bit path in the style of FastLED's `lib8tion` (`led_rgb8_t`, `led_scale8`, `led_blend_rgb8`...) stays available for code that wants it.

## A status LED in a few lines

This program is compiled and run by the host test suite exactly as written.

```c
#include <duneos/led_fx.h>
#include <duneos/led_strip.h>
int status_demo(void)
{
    led_strip_t strip;
    led_fx_params_t p;
    led_rgb16_t frame[LED_STRIP_MAX_PIXELS];
    if (led_strip_open(DUNEOS_LEDSTRIP_DEV, &strip) < 0) return -1;
    led_fx_params_default(&p);
    p.arg = LED_STATUS_BUSY;
    led_segment_t all = { 0, strip.info.count, 0 };
    for (uint32_t t = 0; t < 4000; t += 16) {
        led_fx_render(LED_FX_STATUS, &all, &p, t, 0, frame);
        led_strip_show(&strip, frame, t);
    }
    return led_strip_close(&strip);
}
```

`DUNEOS_LEDSTRIP_DEV` comes from `<duneos/board.h>` for an app with the `ledstrip` capability. The pixel count is read from the node, never written into the app.

## The node

`/dev/ledstrip<N>` has one node per strip, numbered in the order `board.yaml` declares them.

| Operation | Behaviour |
|---|---|
| `open()` | One opener at a time; a second open fails with `EBUSY`. It claims a transmit channel of the RMT peripheral, and fails with `EBUSY` or `ENOMEM` (one log line) when the board has none left: the infrared and sub-GHz emitters hold the others. Needs the GPIO permission. |
| `write()` | Packed R,G,B triplets in linear PWM units, always in R,G,B order. A write of fewer pixels updates the first ones; a longer one is cut to the strip; a length that is zero or not a multiple of 3 is `EINVAL`. It returns once the frame and the latch are on the wire, within a finite wait (`ETIMEDOUT` if the transmitter stalls). |
| `ioctl(LEDSTRIP_GET_INFO)` | Pixel count, chip, wire order, `max_brightness`, `max_ma`, the scale the current budget applied to the last frame, and its estimate in mA. |
| `close()` | Sends one black frame, then releases the channel: a crashed app leaves no LED lit. |

The kernel enforces the board's limits on every frame, brightness first, then the current budget (FastLED's model: 16, 11 and 15 mA per full red, green and blue channel, plus 1 mA idle per LED). A frame over budget is scaled down, never refused. `max_ma` defaults to 100 when `board.yaml` does not say. See [adding a board](../adding-a-board.md) for the `leds:` keys.

### The input ring

A board whose `leds:` entry carries `ring: {around: encoder, offset: N, direction: cw|ccw}` has a kernel trigger that animates the strip from the encoder and the keys, with no app running. Three ioctls on the node control it:

| Ioctl | Behaviour |
|---|---|
| `LEDSTRIP_SET_TRIGGER` (0x02) | Sets the mode (`LEDSTRIP_TRIG_NONE`, `COMET`, `WHEEL`, `GAUGE`, `RAINBOW`, `AMBIENT`), the ambient effect, speed, intensity, the level and the palette (a raw 16-colour one, a built-in, a theme's row of the kernel's table, or 2 to 12 sRGB stops). An unknown mode, effect or palette is `EINVAL`; any mode but none on a strip that is not a ring is `ENOTSUP`. It also restarts the ring from its reference position: the head under the board's `offset`, a half-full gauge. |
| `LEDSTRIP_GET_TRIGGER` (0x03) | Reads the same structure back, with the read-only `frames` counter (frames the trigger has sent since boot) and `claimed` flag (the ring holds its transmit channel); the palette comes back raw. |
| `LEDSTRIP_GET_FRAME` (0x04) | The last frame sent by anyone, after the limits, with the time of each stage of its path, what the trigger took to draw it (`render_us`) and the clock it was built at (`at_ms`). For tests. |

An `O_RDONLY` open is an observer and may call all three; any number coexist. A write open preempts the trigger until it closes. Frames go through the same brightness and current limits as an app's. The transmit channel is claimed when an effect starts and released a second after it ends. No ABI change.

| Mode | What it shows |
|---|---|
| comet | A head that follows the knob, with a palette tail that grows with the turning speed and fades out. |
| wheel | The palette laid around the ring, rotating one pixel per detent, fading out after the last turn. |
| gauge | An arc that grows and shrinks with the turns, coloured along the palette, saturating when full or empty. |
| rainbow | The rainbow's phase follows the knob; it brightens with the turning speed. |
| ambient | Any `led_fx` effect runs continuously while the screen is on; the knob shifts its phase. The only mode with an idle cost; off unless chosen. |

Every mode, ambient included, is dark while the screen is off: the screen going off blanks a lit ring within one tick of the screen policy (250 ms) and the event that wakes the screen lights nothing. A press adds a ripple in the palette's contrasting colour in every mode.

The preferences `led.ring`, `led.ring.mode`, `led.ring.palette`, `led.ring.level`, `led.ring.fx` and `led.ring.stops` select the policy. The values are decimal numbers (`led.ring` `0` or `1`; mode 1 to 5, `LEDSTRIP_TRIG_COMET` to `AMBIENT`; palette 0 to 8, `led_ring_pal_t`; level 8 to 255; fx a `led_fx_id_t`; stops `RRGGBB` joined by commas), so the launcher, which holds the parser for the whole run, carries no table of names; only Settings has the names, to show them. `sdk/led/led_ring.c` and `ring_prefs.c` are the whole of the policy, and an app that applies it carries no colour engine:

- `led_ring_cfg_load()` reads the prefs (`led_ring_cfg_parse()` is the same from strings), `led_ring_trigger()` builds the `LEDSTRIP_SET_TRIGGER` request and `led_ring_apply()` opens the node read-only and sends it. The request names its palette instead of carrying one: `LEDSTRIP_PAL_THEME` with the theme's row in `/share/themes.bin` (`led_ring_theme_index()`, `ring_theme.c`), `LEDSTRIP_PAL_BUILTIN` with a FastLED palette id, `LEDSTRIP_PAL_STOPS` with 2 to 4 custom sRGB colours (`led.ring.stops`, `RRGGBB` each, exactly six hex digits), or `LEDSTRIP_PAL_RAW` with the 16 entries.
- The theme palettes are a table in the kernel's flash, one 16-entry row per system theme, which dbt writes into `board_config.h` of a ring board: `tools/dbt/board_facts.py` runs the integer maths of `lib/ledfx` (the theme's accent, `vif` and category colours, minus those too dark for an LED, as an OKLab gradient) on the host. `tests/host/test_led_ring_policy.c` compares the table with `lib/ledfx` for every theme of `ui_themes_table.h`, byte for byte, so a change on either side that is not made on the other fails the host suite.
- The launcher applies the policy once at start and Settings on every change (its LED ring panel opening, a row changing, a theme saved). Before either has run, the kernel's palette is the default theme's row of the table, not white.

`ledbench ring` prints the geometry, the observers, the head and back pixels (checked against the board's offset and direction), the time to go dark and release the channel, the cap, the rate, the heap after 200 turns, the screen-off blanking and, per mode, the frame the kernel sent for three injected turns next to the host unit's frame for the same turns (`sum`, `host`, `maxdiff`) with the kernel's own time to draw it (`render_us`, from `LEDSTRIP_GET_FRAME`). `ledbench write <n>` sends `n` bare frames and prints the per-frame time next to the wire time of the strip.

An app that holds the GPIO permission can also drive the data pin directly while the strip is open. That is documented, not prevented.

### Device glue

```c
int  led_strip_open(const char *path, led_strip_t *strip);
void led_strip_set_fps(led_strip_t *strip, unsigned fps);   /* default 60, 0 lifts the cap */
int  led_strip_show(led_strip_t *strip, const led_rgb16_t *frame16, uint32_t now_ms);
int  led_strip_refresh(led_strip_t *strip);
int  led_strip_close(led_strip_t *strip);
```

`led_strip_show()` runs `led_output()` with the handle's `brightness16` and dither, then writes at most `fps` frames per second: it returns 0 when it wrote, 1 when the cap skipped the frame, `-errno` on a write error. The first call always writes, and a long gap never banks a burst. The handle carries a 768-byte output buffer (`LED_STRIP_MAX_PIXELS`, 256 by default, defined before the include to change it); a strip with more pixels is refused with `-E2BIG`.

### Segments and status bars

A board that declares `segments:` on its strip (the M5Stack Core's two bars, `left` and `right`) gives an app `DUNEOS_LEDSTRIP_SEG_<NAME>_START`, `_LEN` and `_REVERSE` and `DUNEOS_LEDSTRIP_SEGMENT_COUNT` through `<duneos/board.h>`; build a `led_segment_t` from them rather than hard-coding pixel numbers. To show an app's state on bars, keep the mapping from state to effect a pure function and let a thin layer own the strip: `apps/user/bala/bala_led.c` maps the robot's snapshot (mode, fault, tilt, references, battery) to one `LED_FX_STATUS`, `LED_FX_BREATHE` or `LED_FX_LEVEL` call per segment, and `bala_led_dev.c` opens the strip, renders at 25 fps from the app's main task and closes it on every exit path.

### Linking only the effects an app uses

`led_fx_render()` dispatches every effect from one `switch`, so an app that calls it links all seventeen effects. An app that needs a few compiles `led_fx.c` from a small file of its own that names them:

```c
#include "duneos/led_fx.h"

#define LED_FX_SUBSET ((1u << LED_FX_SOLID) | (1u << LED_FX_BREATHE) | (1u << LED_FX_LEVEL) | (1u << LED_FX_STATUS))

#include "../../../sdk/led/led_fx.c"
```

and lists that file, not `$SDK/led/led_fx.c`, in its `sources`. The dispatcher then calls only those effects and `--gc-sections` drops the rest; rendering an effect outside the mask draws nothing. Without `LED_FX_SUBSET` the object is byte-for-byte the one it always was. `bala` does this (`apps/user/bala/bala_led_fx.c`). `LED_FX_STATE_HDR_BYTES` is the size of the state header (the whole state of `LED_FX_LEVEL`), for an app that sizes a state buffer at compile time.
Under `LED_FX_SUBSET` the effects are smaller and also render slightly differently, so a subset app should not expect the full object's pixels:

- `LED_FX_BREATHE` shapes its swell with a smoothstep over a triangle instead of `led_sin16`, so the curve is the sine's shape within a few percent, not its table values.
- `LED_FX_LEVEL` reads its palette by a plain 8-bit linear interpolation between neighbouring entries, without `led_palette16_get16`'s brightness scaling and blending, so a gradient differs by a few LSB.
- `LED_FX_STATUS` takes its colours from a constant table of linear values instead of the sRGB table, and `led_fx_period_ms()` answers 0 for every effect but `LED_FX_BREATHE`.
- Phases and level products use 32-bit arithmetic, which is exact for the periods and segment lengths the subset accepts.

Measured on the M5Stack Core (`.text` + `.rodata`, bytes), `bala` with its lights is 4,800 B larger than the same app without them (39,719 to 44,519), and its `.data` + `.bss` grows by 48 B. That is about 1.0 KB of SDK code (the four effects and their dispatcher 0.85 KB, the output stage 0.1 KB), 2.0 KB of the app's own LED code (the mapping from robot state to effects 1.05 KB, the device side 0.75 KB, and the two colour tables, the tilt-gauge palette and the backward colour of each theme accent, 0.25 KB), about 0.7 KB of main loop, configuration keys and telemetry, and about 1.1 KB of literal pools, strings and alignment those functions bring. The headless checks are a separate test bin (`bala_leds`, 26 KB, not resident) so the robot's image does not carry them. `bala_safe` grows by 131 B.

## Reference

Error bounds are measured by the host tests against a floating-point reference, over the whole domain when it is small enough and over random cases otherwise.

### Scaling and saturating arithmetic

| Function | Definition | Error |
|---|---|---|
| `led_scale8(x, s)` | `(x * (s + 1)) >> 8` | exact; `s = 255` is the identity |
| `led_scale8_video(x, s)` | `led_scale8` but a non-zero `x` with a non-zero `s` stays non-zero | at most 1 above `led_scale8` |
| `led_qadd8`, `led_qsub8` | saturating add and subtract | exact |
| `led_scale16(x, s)` | `(x * (s + 1)) >> 16` | exact |
| `led_scale16by8(x, s)` | `(x * (s + 1)) >> 8` | exact |
| `led_map8(x, lo, hi)` | `lo + (hi - lo) * x / 255`, rounded; `0 -> lo`, `255 -> hi` | endpoints exact |
| `led_remap16(v, ilo, ihi, olo, ohi)` | `v` clamped to `[ilo, ihi]`, mapped onto `[olo, ohi]` | endpoints exact, at most 0.5 LSB |

### Interpolation

`led_lerp8(a, b, f)` and `led_lerp16(a, b, f)` return `a + (b - a) * f / max`, rounded to nearest. Unlike `lerp8by8`, they reach `b` at `f = max`. `led_lerp8` is monotonic in `f` and within 0.5 LSB (exhaustive over all `a`, `b`, `f`); `led_lerp16` is within 1 LSB.

### Easing and waves

| Function | Definition | Error |
|---|---|---|
| `led_ease8_in_out_quad/cubic/sine` | the ease-in-out curve on 0..255 | 1 LSB |
| `led_ease16_in_out_quad/cubic/sine` | the same on 0..65535 | 4 LSB |
| `led_smoothstep16(x)` | `3t^2 - 2t^3` | 4 LSB |
| `led_triwave8(x)` | `(x < 128 ? x : 255 - x) * 2` | exact |
| `led_quadwave8`, `led_cubicwave8` | the eased triwave | exact |
| `led_sin8(t)`, `led_cos8(t)` | `128 + 127.5 sin(2 pi t / 256)` | 2 |
| `led_sin16(t)`, `led_cos16(t)` | `32767 sin(2 pi t / 65536)` | 0.97 in 32767 (0.003 %) |

All curves are 0 at 0, maximal at the top of the range, and monotonic where the curve is.

### Time generators

`led_beat16(bpm88, now_ms, phase_ms)` is a sawtooth: `bpm88` is beats per minute in 8.8 fixed point (`60 << 8` is 60 BPM), and the output is the phase the beat has at `now_ms + phase_ms`. At 60 BPM, `t = 0, 250, 500, 750, 1000 ms` give `0, 16384, 32768, 49152, 0`. `led_beat8` is its high byte. `led_beatsin8/16(bpm88, lo, hi, now_ms, phase_ms)` is a sine between `lo` and `hi`: `(lo + hi) / 2` at 0, `hi` at a quarter beat, `lo` at three quarters, never outside the range.

`now_ms` is 32-bit. At the 2^32 ms wrap (49.7 days) the phase jumps unless the beat period divides 2^32 ms.

### HSV

| Function | Definition | Error |
|---|---|---|
| `led_hsv8_to_rgb8_rainbow(h, s, v)` | FastLED's rainbow mapping: hue 0 red, 64 yellow, 96 green, 160 blue; even brightness across hues | s = 0 gives grey |
| `led_hsv8_to_rgb8_spectrum(h, s, v)` | six-sector circle over 0..255: hue 0, 85, 170 are R, G, B | within 1 |
| `led_rgb8_to_hsv8(c)` | inverse of the spectrum mapping | round trip within 3 per channel (measured 0) |
| `led_hsv16_to_rgb16(h, s, v)` | the rainbow mapping at 16 bits; `h = hue8 << 8` matches the 8-bit one | within 1 of the 8-bit table; no channel moves by more than 6 in 65535 between consecutive `h` |
| `led_hsv16_to_rgb16_spectrum`, `led_rgb16_to_hsv16` | spectrum mapping and its inverse at 16 bits (used by `LED_SPACE_HSV`) | |

### Linear light and gamma

`led_srgb8_to_linear16(x)` is `round(65535 * f(x / 255))` with `f` the IEC 61966-2-1 transfer function, a committed table. `led_linear16_to_srgb8()` returns the nearest table entry and inverts the table exactly: `led_linear16_to_srgb8(led_srgb8_to_linear16(x)) == x` for all 256 `x`. `led_gamma8(x)` is `round(255 (x / 255)^2.8)`, the cheaper 8-bit path. `led_rgb8_to_rgb16` and `led_rgb16_to_rgb8` apply them per colour.

### OKLab and OKLCh

`led_rgb16_to_oklab`, `led_oklab_to_rgb16` (clamps to the gamut), `led_oklab_to_oklch` and `led_oklch_to_oklab` run in fixed point (Q16, `65536` is 1.0) with an integer cube root and a CORDIC arctangent. Each component of `led_rgb16_to_oklab` is within 0.000105 of the floating-point reference over a large random sample, and a round trip through OKLab over a 16 x 16 x 16 grid of sRGB colours is within 1 LSB of 8-bit sRGB.

### Gradients

`led_mix(a, b, f16, space, dir)` is `a` at `f16 = 0` and `b` at `65535`, exactly, in `LED_SPACE_SRGB`, `LINEAR`, `OKLAB`, `OKLCH` or `HSV`. The hue spaces take a direction: `LED_HUE_SHORTEST`, `LONGEST`, `FORWARD` (increasing hue) or `BACKWARD`. A colour with no hue (grey) borrows the hue of the other end.

`led_fill_gradient(out, n, stops, nstops, space, dir)` spreads 2 to 4 colours evenly over `out[0, n)`; the first and last pixel equal the first and last stop. `led_fill_gradient_offset()` samples the same gradient `offset256 / 256` pixels further along and wraps. `led_fill_rainbow(out, n, start, delta)` gives pixel `i` the hue `start + i * delta`. Every fill writes exactly `[0, n)`.

### Palettes

A palette is a stop list, `led_gradient_stop_t { pos, r, g, b }` (sRGB bytes, `pos` ascending). `led_palette16_from_stops()` and `led_palette256_from_stops()` compile it in a chosen space into a buffer the caller owns: entry `k` of a 16-entry palette is the gradient at position `16 k`, entry `i` of a 256-entry one at position `i`. A stop's own position gives its exact colour.

`led_palette16_get(pal, index8, brightness, flags)` and `led_palette16_get16()` (a 16-bit index) interpolate between entries. `LED_PAL_WRAP` blends indices 240..255 toward entry 0, `LED_PAL_CLAMP` keeps them on entry 15, `LED_PAL_NOBLEND` returns the entry below. Brightness 255 is the identity.

Nine palettes are built in (`led_palette16_builtin(&pal, id)`). `rainbow`, `party`, `ocean`, `forest`, `cloud`, `lava` and `heat` carry the colour stops of FastLED's predefined palettes; `dune` and `aurora` are original.

| Palette | Swatch |
|---|---|
| `LED_PALETTE_RAINBOW` | <span style="display:block;height:1em;background:linear-gradient(90deg,#ff0000 0%,#abab00 17%,#00ff00 33%,#00ab55 50%,#0000ff 67%,#ab0055 84%,#d5002b 100%)"></span> |
| `LED_PALETTE_PARTY` | <span style="display:block;height:1em;background:linear-gradient(90deg,#5500ab 0%,#e5001b 19%,#ab5500 38%,#abab00 50%,#f2000e 69%,#5f00a1 82%,#0007f9 94%)"></span> |
| `LED_PALETTE_OCEAN` | <span style="display:block;height:1em;background:linear-gradient(90deg,#191970 0%,#000080 19%,#0000cd 31%,#2e8b57 38%,#0000ff 56%,#7fffd4 75%,#00ffff 88%,#87cefa 94%)"></span> |
| `LED_PALETTE_FOREST` | <span style="display:block;height:1em;background:linear-gradient(90deg,#006400 0%,#556b2f 13%,#008000 25%,#6b8e23 38%,#66cdaa 56%,#9acd32 69%,#7cfc00 82%,#228b22 94%)"></span> |
| `LED_PALETTE_CLOUD` | <span style="display:block;height:1em;background:linear-gradient(90deg,#0000ff 0%,#00008b 6%,#00008b 44%,#0000ff 50%,#87ceeb 63%,#add8e6 75%,#ffffff 82%,#87ceeb 94%)"></span> |
| `LED_PALETTE_LAVA` | <span style="display:block;height:1em;background:linear-gradient(90deg,#000000 0%,#800000 6%,#800000 19%,#8b0000 31%,#ff0000 56%,#ffa500 63%,#ffffff 69%,#ff0000 82%)"></span> |
| `LED_PALETTE_HEAT` | <span style="display:block;height:1em;background:linear-gradient(90deg,#000000 0%,#ff0000 31%,#ffff00 63%,#ffffff 100%)"></span> |
| `LED_PALETTE_DUNE` | <span style="display:block;height:1em;background:linear-gradient(90deg,#f2cd8f 0%,#e88728 25%,#a8381e 50%,#5c2460 75%,#121640 100%)"></span> |
| `LED_PALETTE_AURORA` | <span style="display:block;height:1em;background:linear-gradient(90deg,#00281e 0%,#00c86e 27%,#1e78c8 55%,#9628d2 78%,#00281e 100%)"></span> |

### Blending and fading

Each function has an `_rgb8` and an `_rgb16` form (`_rgb16` is linear light).

| Function | Definition |
|---|---|
| `led_blend_rgb8/_rgb16(a, b, amount)`, `led_nblend_*` | per-channel lerp, endpoints exact; `led_nblend` writes into its first argument |
| `led_blend_oklab(a, b, amount)` | the blend in OKLab |
| `led_add_sat_*`, `led_sub_sat_*` | saturating add and subtract |
| `led_screen_*` | `255 - (255 - a)(255 - b) / 255`, rounded (65535 for 16-bit) |
| `led_multiply_*` | `a b / 255`, rounded |
| `led_fade_to_black_by_*(px, n, fade)` | scales every channel by `255 - fade`; the 16-bit form is gamma-correct |
| `led_fade_light_by_*` | as `led_scale8_video`: a non-zero channel stays non-zero |
| `led_blur1d_*(px, n, amount)` | each pixel gives `amount / 512` of itself to each neighbour; light that would leave the ends is lost, so the channel sum never increases; the loss of one pass is at most 252 per channel |

### Randomness and noise

`led_rng_seed(&rng, seed)` accepts every seed, 0 included. `led_random32/16/8()` is a xorshift32 generator: the same seed gives the same sequence, and over 65 536 draws each of 16 buckets is within 4 % of its expected count. `led_random8_range(lo, hi)` is in `[lo, hi)`.

`led_noise8_1d/2d` and `led_noise16_1d/2d` are gradient noise on a hashed lattice, with no permutation table. Coordinates are 8.8 fixed point (one lattice cell is 256 units). Measured: `noise8_1d` spans 2..254 with mean 127.5 and changes by at most 2 per 1/256 step; `noise8_2d` spans 0..255, mean 128.2, step at most 3; two seeds correlate within 0.03.

### Output stage

`led_apply_brightness16(v, b)` is `v * (b + 1) >> 16`; `65535` is the identity. `led_output(in, out_rgb, n, brightness16, frame)` applies it, then a temporal dither: the output is the high byte of the 16-bit value, plus one in the frames where a bit-reversed threshold of `(frame, pixel, channel)` falls below the low byte. Over any 256 consecutive frames the outputs sum to exactly the 16-bit value's worth, so the mean light is exact, and a fade at low brightness steps by one level at a time instead of holding and jumping. The dither is a pure function of its arguments; pass a frame counter that increments by one per written frame (`led_strip_show()` does). `led_output_nodither()` rounds to the nearest byte instead.

The longest run of identical outputs for a value whose fractional part `f` (0..255) lies in 32..224 is 7 frames; in general it is at most `512 / min(f, 256 - f) + 2`, since a small fraction must still average out. A 10 s linear fade from white to black at brightness 10/255, sampled at 100 fps, holds the same 16-bit value for at most 1 frame before the dither, where the equivalent chain of `led_scale8` on bytes holds one value for 94 frames.

`led_power_estimate_ma(rgb, n)` is the kernel's current model, so an app can predict the cap before writing.

### Perceptual checks

Midpoint of two colours, measured as the difference between the OKLab lightness of the mix and the mean lightness of its ends:

| Pair | `LED_SPACE_OKLAB` | naive blend of sRGB bytes |
|---|---|---|
| blue to yellow | 0.0000 | 0.1104 |
| red to green | 0.0000 | 0.1674 |

A fade to 50 % in linear light is exactly half the light; the same fade on sRGB bytes is 0.1972 off in lightness for white, 0.1489 for orange and 0.1518 for sky blue. That is why the SDK keeps colours linear until the last step.

### 2-D

`led_xy(x, y, w, h, flags)` maps a matrix to a strip index. `LED_XY_SERPENTINE` runs odd rows backwards, `LED_XY_TRANSPOSE` makes the strip column-major (it swaps `x`/`y` and `w`/`h` first, then reverses odd rows if serpentine). It is a bijection onto `[0, w * h)`; an out-of-range `x` or `y` gives `LED_XY_INVALID` (0xFFFF).

## Effects

An effect renders one segment `{start, len, reverse}` of a linear frame from `(now_ms, params, state)` and writes exactly that segment. Several segments render into one frame. Effects hold no table and no maths beyond the `led_*` calls they compose. `led_fx_params_t` carries `speed`, `intensity`, an optional palette, up to three colours, a seed and an argument.

Stateful effects (twinkle, sparkle, fire, meteor, level) advance in fixed 20 ms steps of their own clock, so the picture does not depend on the frame rate; their state is a buffer of `led_fx_state_size()` bytes, 4-aligned and cleared by `led_fx_reset()`. Periodic effects run with a period of `250 + 7750 * (255 - speed)^2 / 65025` ms, four times longer for rainbow, rainbow cycle and palette flow.

| Effect | What it shows | `intensity` |
|---|---|---|
| `LED_FX_SOLID` | colour 0 everywhere | |
| `LED_FX_BREATHE` | brightness swells and fades | depth of the swing |
| `LED_FX_BLINK` | colour 0, then colour 1 | share of the period lit |
| `LED_FX_RAINBOW` | one hue for the whole segment, advancing | saturation |
| `LED_FX_RAINBOW_CYCLE` | a rainbow that scrolls | hue spread per pixel |
| `LED_FX_WIPE` | colour 0 sweeps over colour 1 | |
| `LED_FX_THEATER_CHASE` | every third pixel lit, stepping | |
| `LED_FX_SCANNER` | a bright pixel bouncing end to end with a trail | trail length |
| `LED_FX_COMET` | a head that wraps, with a trail | trail length |
| `LED_FX_TWINKLE` | pixels fade in and out with palette colours | share lit |
| `LED_FX_SPARKLE` | flashes of colour 0 on colour 1 | flash density |
| `LED_FX_FIRE` | a heat diffusion on the heat palette | sparking |
| `LED_FX_METEOR` | a head with a decaying random trail | trail decay |
| `LED_FX_GRADIENT` | `led_fill_gradient` over the colours | |
| `LED_FX_PALETTE_FLOW` | the palette scrolling along the segment | |
| `LED_FX_LEVEL` | a level bar (`arg` 0..65535), with a falling peak marker | |
| `LED_FX_STATUS` | `arg` selects off, ok (steady green), busy (breathing blue), warn (amber, 1 Hz), error (red, 2 Hz) | |

`LED_FX_COLOR_OVERRIDE` in `flags` makes the status effect use `color[0]` instead of its own colour.

Fire is a reimplementation of the Fire2012 scheme (cool, drift upward, spark, map heat to colour). The other effects are written from their description.

## Porting from FastLED

| FastLED | `sdk/led` | Note |
|---|---|---|
| `scale8`, `scale8_video`, `qadd8`, `qsub8`, `scale16`, `scale16by8` | `led_scale8`, `led_scale8_video`, `led_qadd8`, `led_qsub8`, `led_scale16`, `led_scale16by8` | same definitions |
| `lerp8by8`, `lerp16by16` | `led_lerp8`, `led_lerp16` | reach the second argument at full scale |
| `map8` | `led_map8` | |
| `ease8InOutQuad/Cubic/Approx` | `led_ease8_in_out_quad/cubic/sine` | |
| `triwave8`, `quadwave8`, `cubicwave8` | `led_triwave8`, `led_quadwave8`, `led_cubicwave8` | |
| `sin8`, `cos8`, `sin16`, `cos16` | `led_sin8`, `led_cos8`, `led_sin16`, `led_cos16` | `led_sin16` is within 0.003 % |
| `beat8`, `beat16`, `beatsin8`, `beatsin16` | `led_beat8`, `led_beat16`, `led_beatsin8`, `led_beatsin16` | take `now_ms` as an argument |
| `CHSV`, `hsv2rgb_rainbow`, `hsv2rgb_spectrum` | `led_hsv8_to_rgb8_rainbow`, `led_hsv8_to_rgb8_spectrum` | |
| `nblend`, `blend` | `led_nblend_rgb8`, `led_blend_rgb8` | |
| `fadeToBlackBy`, `fade_video` | `led_fade_to_black_by_*`, `led_fade_light_by_*` | |
| `blur1d` | `led_blur1d_*` | |
| `fill_gradient`, `fill_rainbow` | `led_fill_gradient`, `led_fill_rainbow` | gradients mix in a chosen space |
| `CRGBPalette16`, `ColorFromPalette` | `led_palette16_t`, `led_palette16_get` | |
| `random8`, `random16` | `led_random8`, `led_random16` | take a `led_rng_t *` |
| `inoise8`, `inoise16` | `led_noise8_2d`, `led_noise16_2d` | hashed lattice, a different pattern |
| `XY` helpers | `led_xy` | |
| `calculate_max_brightness_for_power_mW` | `led_power_estimate_ma` | the kernel enforces the budget |

## Size and speed

The constant data of `sdk/led` is the tables (sRGB to linear 512 B, 8-bit gamma 256 B, sine and arctangent about 160 B) and the nine palettes' stops: about 1.2 KiB (measured 1230 B with `xtensa-esp32s3-elf-size -A`, summing `.rodata*` and `.data.rel.ro*` over the `sdk/led` objects of the `ledbench` build; the host test reports the same arrays). An app pays only for the files it links.

Run `ledbench math` on a board to get its own figures: one `bench <function> ns_per_px=<n>` line for the arithmetic, blending, HSV, palette, noise, output and blur functions, and one `bench fx <effect> ns_per_px=<n>` line for every effect, each timed over at least 100 000 pixel operations. `ledbench frames N` and `ledbench capped N` report the frame rate the node reaches uncapped and under the default cap (`frames` adds a `ledstrip stages` line: the mean time per frame of the limits and wire reorder, of queueing the symbols on the transmitter, of waiting for the last pulse and the latch, and of the whole bench loop, read from `LEDSTRIP_GET_FRAME`), and `ledbench cap` shows the current budget at work on a full-white frame.

`ledbench math` prints nanoseconds per pixel (`ns_per_px`); multiply by the CPU clock in GHz (240 MHz on the ESP32-S3, so 0.24) to get cycles per pixel. The benchmark sleeps between batches of pixels and leaves the sleep out of the figure, so the other tasks keep running during the run. Start it with `run ledbench math`: `ledbench` is a user app on the SD card, and only `run` searches `/sd/apps`.

| Function | T-Embed ns per pixel | T-Embed cycles per pixel at 240 MHz | CardPuter ns per pixel | CardPuter cycles per pixel at 240 MHz | M5Stack Core ns per pixel | M5Stack Core cycles per pixel at the clock of its sdkconfig |
|---|---|---|---|---|---|---|
| `led_scale8` | 250 | 60 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_blend_rgb8` | 971 | 233 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_blend_rgb16` | 3047 | 731 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_blend_oklab` | 36652 | 8796 | 37529 | 9007 | not yet measured | not yet measured |
| `led_hsv8_to_rgb8_rainbow` | 783 | 188 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_hsv16_to_rgb16` | 572 | 137 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_palette16_get` | 3094 | 743 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_palette16_get16` | 3163 | 759 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `led_noise8_2d` | 6587 | 1581 | 6879 | 1651 | not yet measured | not yet measured |
| `led_output` | 1232 | 296 | 1265 | 304 | not yet measured | not yet measured |
| `led_blur1d` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx solid` | 216 | 52 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx breathe` | 246 | 59 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx blink` | 218 | 52 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx rainbow` | 233 | 56 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx rainbow_cycle` | 584 | 140 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx wipe` | 252 | 60 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx theater_chase` | 278 | 67 | within 5% of the T-Embed's | within 5% of the T-Embed's | not yet measured | not yet measured |
| `fx scanner` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx comet` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx twinkle` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx sparkle` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx fire` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx meteor` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx gradient` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx palette_flow` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx level` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |
| `fx status` | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured | not yet measured |

OKLab is the costly path. The 8-bit and linear paths remain for code that cannot afford it.

### Frame rate

Measured on both boards with `ledbench frames 200` (uncapped), `ledbench capped 120` and `ledbench cap`:

| Measurement | T-Embed (8 px, 200 mA) | CardPuter (1 px, 100 mA) |
|---|---|---|
| uncapped frames per second | 480.9 | 1920.2 |
| default cap, frames per second | 60.4 | 60.4 |
| budget on a full-white frame | `est_ma=199 max_ma=200` | `est_ma=43 max_ma=100` |
| a second opener | `EBUSY` | `EBUSY` |

The wire time of a frame is the bits at the chip's rate plus the latch (1.25 us per bit and 280 us for a WS2812): 520 us for 8 pixels, 310 us for one. The two uncapped figures are 2079 us and 521 us per frame. Taking a frame to cost `a + b x pixels`, the two boards give `a` of about 300 us (the latch and the fixed cost of a write: the ioctl-free path through the VFS, the lock, the brightness and current stage) and `b` of about 223 us per pixel, against 30 us of wire time per pixel. What grows with the strip is not the arithmetic: the kernel's frame stage is a few microseconds of integer work for 8 pixels, and the SDK's output stage costs 1.2 us per pixel (table above). It follows the transmit path: the encoder callback refills the peripheral's 48-symbol memory block half by half, one interrupt per 24 symbols, which is one pixel, and the interrupt runs code in flash. That is the working explanation of the slope, read off two points and from the code, not yet a measurement of each stage. An 8-pixel strip measured 481 frames per second on the T-Embed against the board script's band of 500, not the 1900 its wire time would allow. `ledbench frames` now prints the time of each stage of a frame (a `ledstrip stages` line) so that the next measurement on the board settles whether the loss is the driver's or the transmit path's; the band stays at 500 until those figures are in.

`ledbench write <n>` isolates the node from the SDK: `n` bare `write()` calls, printed as `ns_per_frame`, `wire_us` and `overhead_us` (the per-frame time less the wire time), so the next measurement on a board separates the transmit path from the rest.

### What the ring costs

Measured against the tree before the ring, on the T-Embed build (linker map of the kernel, `.text` plus `.rodata` of each app's `app.elf`). The kernel part exists only on a board that declares a `ring:`.

| Item | Growth |
|---|---|
| kernel `.bss`, whole kernel | +224 B (the input trigger's own state is 208 B), no `.data` |
| kernel `.flash.text` | +16380 B, executed from flash |
| kernel `.flash.rodata` | +2144 B, of which 1056 B is the theme palette table |
| kernel binary | +18512 B |
| launcher, `.text` + `.rodata` | +934 B (allowance 1024 B) |
| Settings, `.text` + `.rodata` | +2468 B (allowance 3072 B) |
| CardPuter kernel (no `ring:`) | no trigger symbol in the map; `.dram0.bss` and `.dram0.data` unchanged |
| heap at init | one one-shot timer from the OSAL; not measured on a board |

The launcher and Settings link no colour engine: a theme is a row of the kernel's table, chosen by index, and the stored configuration holds numbers, so neither app parses a name or builds a palette.

## Licensing

`sdk/led` reimplements ideas and constants from FastLED (MIT): the `lib8tion` function family, the palettes marked above, the current model and the Fire2012 scheme. The notice is in `lib/ledfx/NOTICE.md`. The OKLab pipeline, the dither, the noise, the `dune` and `aurora` palettes and the other effects are original to DuneOS.
