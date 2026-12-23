# ADR 056 — Backlight brightness: `/dev/backlight0`, kernel-owned BL, a `brightness` pref

**Status:** Proposed · 2026-12-15 — accepted once SETTINGS-04's board runs (ROADMAP §6) are recorded.

**Update (ADR 084):** the node and its ioctls are replaced by `/sys/class/backlight/backlight0/{brightness,max_brightness,actual_brightness}`; writing needs FB and FS_WRITE. The kernel-owned BL line and the `brightness` pref below stand.

## Context

The backlight was on or off. On the T-Embed `st7789_hw.c` drove `DUNEOS_DISPLAY_BL_PIN` with `gpio_set_level`; on the CardPuter, which has no `/dev/fb0`, userspace `libst7789` wrote the pin through `/dev/gpiochip0`. PWR-01 ([051](051-screen-idle-policy.md)) already arbitrated those writes while the screen is off, but only the value write, and wake restored a binary level. Nothing used LEDC, and [021](021-pwm-device-interface.md) (`/dev/pwmchip0`) is still only a decision shape. The T-Embed's `board.yaml` names an AW9364, which dims by counting pulses on its enable pin (16 steps), not by duty.

## Decision

**A node, `/dev/backlight0`, on every board whose `display.bl_pin >= 0`**, gated by the existing `DUNEOS_PERM_FB` bit (a row in `dev_node_perm()`, [047](047-fs-read-and-device-bits-at-call-time.md)'s table and `test_dev_nodes`). Three ioctls in `<duneos/backlight_ioctl.h>`, values append-only: `BACKLIGHT_GET_INFO` (`dimmable`, `hw_steps`), `BACKLIGHT_GET` and `BACKLIGHT_SET` (a `uint32_t` percent). The device is not on `/dev/fb0` (absent on the CardPuter) nor on `/dev/input/event0`.

**The scale is a percent, 0-100.** 0 is off; `SET` above 100 fails `-1`/`EINVAL`; on a board that cannot dim any non-zero level means on. The level resets to 100 at every boot. The UI floor is 10 (the Settings range is 10-100 in steps of 10) so a user cannot lock themselves out with a black screen. The mapping is linear; a gamma curve is revisited only if the board run shows 10-50 % indistinguishable.

**The kernel is the single owner of the BL line.** `drv_backlight.c` is the only code that configures or writes the pin. `st7789_hw` asks it for light (`backlight_lit`), `screen_power` and the fb sleep path ask it to go dark and come back (`backlight_screen_off/on`), and `drv_gpio.c` hands it every `/dev/gpiochip0` write to the pin: **both the direction change and the value write** of a GPIO line request (before the GPIO v2 interface these were two per-pin ioctls), because `gpio_set_direction` reconnects the pad to the GPIO matrix and silently detaches LEDC, and `libst7789` calls it on every display app's open. Level 1 then means "on at the current level" and level 0 means off. The driver keeps three facts, the level, whether the panel asked for light, and whether the screen is off, and applies `level` only when it is lit and the screen is on. While the screen is off a `SET` or a gpiochip write is recorded, not applied, and does not wake the screen (an app is not activity, 051). **Wake restores the current level, never 100 %.** `BACKLIGHT_SET` does not light a line nobody asked to light: a splash that applies the saved level before `libst7789` has initialised the panel must not show uninitialised panel RAM.

**Three modes, declared by `board.yaml` `display.backlight: {mode, active_low, pwm_freq_hz}`.** Absent means `switch`, active-high: today's behaviour.

- `pwm`: LEDC through a new kernel-internal `hal_pwm` (`duneos/hal_pwm.h`, no SDK type; the LEDC vocabulary stays in `arch/xtensa_esp32s3/hal/hal_pwm.c`, [021](021-pwm-device-interface.md)'s layering). 10-bit resolution, `pwm_freq_hz` 100-20000, default 1000. The CardPuter declares this.
- `pulse`: AW9364-class. The enable pin is held low more than 2.5 ms (4 ms: `vTaskDelay` of 3 ticks guarantees only 2) to switch the chip off, raised to switch it on at its brightest step, and each further pulse steps down one of 16 levels, wrapping from 1 to 16. A train is a few microseconds per pulse inside a critical section; the off hold uses `osal_delay_ms`, never the busy-wait HAL. The T-Embed declares this; if the board run shows erratic steps the fallback is a one-line switch to `pwm`.
- `switch`: an on/off line, with `active_low`.

bspgen validates the key (unknown key with a did-you-mean, unknown mode, non-bool `active_low`, an out-of-range `pwm_freq_hz`, `pwm_freq_hz` without `mode: pwm`, `backlight:` without a `bl_pin`), emits `DUNEOS_DISPLAY_BL_MODE_{PWM,PULSE,SWITCH}`, `DUNEOS_DISPLAY_BL_ACTIVE_LOW` and, for `pwm`, `DUNEOS_DISPLAY_BL_PWM_FREQ_HZ` into the kernel's `board_config.h`, and `CONFIG_DUNEOS_DRV_BACKLIGHT=y` for any display with a `bl_pin`. The defaults live in `board_facts.py`. Apps get no new macro: they ask the node at run time ([024](024-board-driven-responsive-views.md)). `hal_pwm.c` is in the arch SRCS only under `CONFIG_DUNEOS_DRV_BACKLIGHT` (the kernel is `WHOLE_ARCHIVE`, so an unguarded entry would link LEDC into every board).

**The pure mapping** (percent to duty with polarity, percent to pulse step, pulses between two steps with wrap-around) is `backlight_level.c`, built by `tests/host` with the host compiler.

**The preference is `brightness`**, a decimal 10-100 in the prefs file ([054](054-persisted-system-preferences.md)), flat like `theme`. The kernel does not read prefs, so the boot re-apply is userspace: **splash** reads the pref and applies a valid value through `BACKLIGHT_SET` before `gfx_open_mode`, so the panel first lights at the saved level. A missing pref, `/data` or node applies nothing and the board stays at 100 %. A profile without splash is headless and keeps 100 %. `sdk/display/backlight.{c,h}` holds the parser and the open/get/set/apply helpers that splash and Settings share. Settings lists a Brightness entry after Theme only when the node opens and reports `dimmable`; PREV/NEXT apply live, VALIDATE saves, BACK restores the level read on entry.

**No ABI bump.** A new ioctl on a new node, no exported symbol, `symbols.c` and `abi.h` untouched; the precedent is [051](051-screen-idle-policy.md) and [042](042-input-intents-in-the-sdk.md).

## Consequences

- The T-Embed's boot lights the panel at 100 % over a black screen (cleared by `st7789_hw_init`) from kernel init until splash applies the saved level; this brief flash is expected there (a no-splash profile must still light the panel, so the kernel cannot defer it). The CardPuter, whose panel is lit by splash, has none.
- If the driver fails to initialise, `backlight_lit` falls back to plain on/off on the pin so the panel still lights.
- `/dev/gpiochip0` can no longer drive the BL pin. A userspace app that needs the pin raw has no way to; none does.
- `screen_power_bl_write_allowed()` is gone: the driver's record is the single source of the level.
- `duneos_pwr` now reaches an LEDC update on the CardPuter and a pulse train on the T-Embed on the same stack; the high-water mark is a board-run item (LEG-37).
- `esp_driver_ledc` joins the arch's unconditional `DUNEOS_KERNEL_REQUIRES` (`CONFIG_*` is empty in the requirements phase), so every ESP32-S3 board resolves the component; `hal_pwm.c` is guarded by `CONFIG_DUNEOS_DRV_BACKLIGHT`, so LEDC code is linked on every board that declares a backlight, including the pulse one, where it is unused.

## Alternatives rejected

- An ioctl on `/dev/fb0`: absent on the CardPuter.
- An ioctl on `/dev/input/event0`: it would reuse the screen-timeout neighbour but is the wrong noun.
- `/dev/pwmchip0` first ([021](021-pwm-device-interface.md)): a general PWM node and `PERM_PWM` are not needed to dim one pin.
- The kernel reading `/data` at boot: [054](054-persisted-system-preferences.md) rules it out.
- A launcher or init service re-applying the pref: splash already runs first in every graphical profile and holds FB and FS_READ.
- A gamma mapping and a 0-255 scale: no evidence yet that either is needed.
