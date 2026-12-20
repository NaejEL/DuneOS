# ADR 077 — Addressable LED strips: `/dev/ledstrip<N>`, linear-light writes, and limits the kernel enforces

**Status:** Proposed · 2026-12-20 — accepted once the headless run on the CardPuter and the T-Embed passes (`tests/board/ledstrip.yaml`) and the owner's visual checks are done (`specs/SPEC-led-01-addressable-leds.md`, AC27 and AC28).

## Context

Both bench boards carry addressable LEDs (the CardPuter one, the T-Embed eight) and `board.yaml` already lists them with `type: ws2812`, but nothing drives them: the timing is a 400 ns pulse train that a task cannot keep, and the M5Stack Core's SK6812 bars are next. An app that can already use the GPIO permission could bit-bang the pin, badly and without any limit on the current a frame asks of a supply that also feeds the radio, the infrared LED and the amplifier. There is also no colour code in the SDK worth the name: fading a byte in sRGB, or blending two colours there, is visibly wrong, and an 8-bit fade at low brightness steps and flickers.

## Decision

1. **One node per declared strip, `/dev/ledstrip<N>`**, `N` in the declaration order of the `ws2812` and `sk6812` entries of `leds:`. `write()` takes packed R,G,B triplets in **linear-light PWM units** (0 off, 255 full duty), always in R,G,B order; the kernel reorders them to the strip's wire order (`order:` in `board.yaml`). `ioctl(LEDSTRIP_GET_INFO)` returns the count, chip, wire order, `max_brightness`, `max_ma`, the scale the current budget applied to the last frame and its estimate. A single opener (a second `open()` is `EBUSY`); `close()` sends one black frame and releases the channel, so a crashed app leaves no LED lit. A named invention under [019](019-linux-device-interface-semantics.md): Linux has no userspace character device for these strips.
2. **The permission is `DUNEOS_PERM_GPIO`; no new bit, no ABI bump.** An app with GPIO can already drive the pin raw, so a separate bit would protect nothing. [047](047-fs-read-and-device-bits-at-call-time.md) gains the row `ledstrip<digits>` and nothing is exported: `abi.h` and `symbols.c` are unchanged.
3. **The RMT channel is claimed at `open()`**, one memory block refilled by an encoder, and released at `close()`; nothing is claimed at boot. The infrared and sub-GHz emitters hold the other transmit blocks of the T-Embed, so a failed claim is an errno (`EBUSY` or `ENOMEM`) and one `klog_w`, never an abort. `write()` waits for the last pulse with a finite bound (`ETIMEDOUT` on a stall); no wait in the driver is unbounded.
4. **The kernel enforces the board's power limits on every frame**, through a pure unit shared with the SDK (`lib/ledstrip`, [043](043-shared-pure-units.md)): `max_brightness` first, then a current budget `max_ma` under FastLED's model (16, 11 and 15 mA per full red, green and blue channel, plus 1 mA idle per LED). A frame over budget is scaled down, never refused. The default is 100 mA; the T-Embed declares 200. A full-white WS2812 draws more than the model says (45 to 60 mA), so the defaults are conservative, and the T-Embed's switched rail also feeds the CC1101, the IR LED and the amplifier.
5. **The SDK works in linear light.** `sdk/led` decodes sRGB and HSV colours to 16-bit linear, blends, fades and scales there, and `led_output()` applies the global brightness and a temporal dither that produces the 8-bit bytes the node takes. The mean of the dither over 256 frames is exact and the sequence is bit-reversed, so a slow fade at low brightness steps one level at a time. The perceptual space is OKLab/OKLCh in fixed point (no floating point anywhere in `sdk/led`): a gradient between blue and yellow keeps its lightness where a blend of sRGB bytes sags by about 0.11.

## Consequences

- ABI unchanged. The kernel gains one driver (registered at priority 5, nothing claimed at registration), one HAL file (`hal_ledstrip.c`, on the ESP-IDF RMT; the plain ESP32 shares it) and `.bss` per strip: the pixel buffer and the wire buffer, `3 x size` bytes each (24 bytes each on the T-Embed, 3 on the CardPuter).
- A board gets the node by declaring a strip; bspgen validates the keys (`type`, `size`, `order`, `max_brightness`, `max_ma`), refuses a strip pin another section claims, and emits `CONFIG_DUNEOS_DRV_LEDSTRIP` and the `DUNEOS_LEDSTRIP<n>_*` macros. A board with no strip gets byte-identical generated files and no driver.
- An app declares `capabilities: [ledstrip]` and `requires: {ledstrip: true}`; boardgen gives it `DUNEOS_LEDSTRIP_DEV`.
- `ledbench rmt` records, per board, which transmit blocks are free when the strip is open; it must not crash or reboot the board.
- The 3.3 V data line into 5 V LEDs, the pulse timing's tolerance and the T-Embed's pin and count are proved only on the bench, by the owner's visual checks.
- 8-bit effects keep working (`led_rgb8_t`, `led_scale8`...), but the effect engine and the output stage are 16-bit.

## Addendum — triggers

The node gains three ioctls (`LEDSTRIP_SET_TRIGGER`, `GET_TRIGGER`, `GET_FRAME`) and a kernel client that animates a board's encoder ring from input events. A write open still takes the strip from it, and the power limits of decision 4 still apply to its frames. Decision 1's single opener now applies to write opens (`O_WRONLY`, `O_RDWR`) only: an `O_RDONLY` open is an observer. It claims no transmit channel, any number coexist with each other and with the writer, `write()` on one is `EBADF`, and it carries the ioctls. The colour engine moved to `lib/ledfx` so the kernel compiles the same files as `sdk/led`. See [081](081-led-triggers-input-ring.md).

## Alternatives considered

- **A GPIO-only strip driver in userspace.** The timing cannot be held by a task, and the power limit would be a convention.
- **`write()` of sRGB bytes with the gamma in the kernel.** Mixing tone curves into the node would hide what the strip receives, and an app that wants its own curve could not have it. The node takes duty, and the SDK owns the curve.
- **A new permission bit.** Rejected for the reason above.
- **Floating point in the SDK.** Apps are linked statically and an integer SDK gives the same result on every architecture, which the host tests assert exactly. `ledbench math` makes the cost of the fixed-point OKLab visible.
