Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/backlight_ioctl.h, kernel/duneos_kernel/include/duneos/hal_pwm.h, arch/xtensa_esp32s3/hal/hal_pwm.c, arch/xtensa_esp32s3/arch.cmake, kernel/duneos_kernel/src/drivers/display/**, kernel/duneos_kernel/src/drivers/backlight/**, kernel/duneos_kernel/src/power/screen_power.c, kernel/duneos_kernel/src/power/screen_power.h, kernel/duneos_kernel/src/drivers/gpio/drv_gpio.c, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/boardgen.py, tools/dbt/tests/test_bspgen_backlight.py, tools/dbt/tests/test_*.py, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, sdk/display/backlight.c, sdk/display/include/duneos/backlight.h, sdk/display/**, apps/user/settings/**, apps/user/splash/**, tests/host/test_backlight_level.c, tests/host/test_backlight_pref.c, tests/host/test_fs_perm.c, tests/host/test_settings_model.c, tests/host/Makefile, docs/adr/056-*.md, docs/adr/README.md, docs/adr/047-fs-read-and-device-bits-at-call-time.md, docs/adr/051-screen-idle-policy.md, docs/adr/054-persisted-system-preferences.md, docs/dev/kernel-internals.md, docs/dev/adding-a-board.md, docs/dev/sdk/graphics.md, docs/dev/port-inventory.md, docs/user/*.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-settings-04-backlight.md
Depends on: SETTINGS-02 (merged: `duneos_pref_get/set`, ADR 054), PWR-01 (merged: `screen_power.c`, ADR 051)
Priority: 2
Delivered when: the CardPuter and T-Embed two-board run (AC20–AC24) is recorded in ROADMAP §6 "Pending board runs", with no stack-overflow report, no end-of-stack watchpoint and no watchdog reboot (LEG-37)
Verified: factory-run-20261215-042844

# SPEC — SETTINGS-04: backlight brightness

## Context

- **Backlight is on/off only today.**
  - T-Embed: `st7789_hw.c:60-62,120-121,137-144` drives `DUNEOS_DISPLAY_BL_PIN` with `gpio_config`/`gpio_set_level` (ESP-IDF directly). `drv_fb_st7789_set_sleep()` (`drv_fb_st7789.c:166-186`) turns it off and on around SLPIN/SLPOUT.
  - CardPuter: `CONFIG_DUNEOS_DRV_FB` is emitted only on PSRAM boards (`duneos-bspgen.py:1267`), so the CardPuter has no `/dev/fb0`. Userspace `libst7789` drives BL through `/dev/gpiochip0` (`libst7789.c:152,177`: `SET_DIR` output, level 0, then level 1).
- **PWR-01 (ADR 051).**
  - `screen_power.c` owns the screen-off-on-idle policy. `panel_off()` and `panel_on()` write BL as 0/1, or go through `drv_fb_st7789_set_sleep`.
  - `screen_power_bl_write_allowed()` (`drv_gpio.c:134`) records a userspace BL write while the screen is off. Only `GPIOCHIP_SET_VALUE` is gated; `SET_DIR` is not.
  - Wake restores the last requested level, which is binary today.
- **Prefs (ADR 054).**
  - `duneos_pref_get/set` live in libdune and back the `/data/settings/prefs` file.
  - ADR 054: "the kernel does not read prefs". The boot re-apply therefore has to come from userspace.
- **Nothing uses LEDC yet.** There is no `hal_pwm`. ADR 021 (Proposed) fixes the layering: LEDC vocabulary stays in `arch/*/hal/hal_pwm.c`. `/dev/pwmchip0` itself is not implemented.
- **Boards.**
  - CardPuter: `display.bl_pin: 38`. Active-high is inferred from the current code lighting the panel with level 1.
  - T-Embed: `display.bl_pin: 21`, and its `board.yaml:31` names an **AW9364** backlight driver. That chip dims by counting pulses on its enable pin (16 steps); it does not dim by PWM duty. See Q1.
- **Permissions.** `fs_perm.c dev_node_perm()` refuses any unmapped `/dev` node (PERM-03). Settings (869) and splash (549) both hold FB, FS_READ, GPIO and SPI.
- **Free ADR number.** `docs/adr/` ends at 054, so the next free number is **055** at drafting time (main took 055 for SD administration, so this ADR is **056**).

## Scope

**Goals**
1. A kernel backlight device, `/dev/backlight0`, present on every board whose `display.bl_pin >= 0`. It has three ioctls: info, get and set. The level is in percent.
2. The board declares the backlight mode and polarity in `board.yaml` `display.backlight`. bspgen validates it and translates it into `board_config.h` and `sdkconfig.board`.
3. A PWM mode on ESP32-S3 LEDC behind a new `hal_pwm` (ADR 021 layering), plus a pulse mode (AW9364-class) and an on/off `switch` mode.
4. The kernel is the single owner of the BL line:
   - `st7789_hw`, `screen_power` and `/dev/gpiochip0` writes to BL all go through the backlight driver.
   - Wake restores the current level, never 100% by default.
5. A `brightness` pref. Settings saves it. Splash re-applies it at boot before the panel lights.
6. A Brightness control in Settings, shown only when the device reports dimming.

**Design (contract only)**
- **Header and ioctls.**
  - New header `<duneos/backlight_ioctl.h>`. Command values are append-only.
  - `BACKLIGHT_GET_INFO` returns a fixed-size POD with `dimmable` (0/1) and `hw_steps` (LEDC resolution steps, 16 for pulse, 1 for switch).
  - `BACKLIGHT_GET` and `BACKLIGHT_SET` take a `uint32_t` percent, 0–100. `SET` above 100 fails with -1/`EINVAL`. 0 means off.
  - On a non-dimmable board, any non-zero value means on.
  - The level resets to 100 at every boot.
- **Node permission.** `backlight0` is gated by `DUNEOS_PERM_FB`.
- **Pure mapping unit** (no ESP-IDF, host-tested):
  - percent → LEDC duty, with polarity;
  - percent → pulse step;
  - the pulse count needed to go from one step to another.
- **Screen off.**
  - While the screen is off (PWR-01), `BACKLIGHT_SET` is recorded but not applied. It does not wake the screen (ADR 051: an app is not activity).
  - `GPIOCHIP_SET_VALUE` and `GPIOCHIP_SET_DIR` on BL never reconfigure the pin. Level 1 means "on at the current level" and level 0 means off. Both are recorded while the screen is off.
- **SDK helper and pref.** A helper in `sdk/display/backlight.{c,h}` parses the `brightness` pref (decimal 10..100; anything else is ignored) and applies it. Splash and Settings share it.

## Acceptance criteria

**Board configuration (bspgen)**
- [ ] AC1 — `display.backlight: {mode: pwm|pulse|switch, active_low: bool, pwm_freq_hz: int}` generates the right output.
  - Each mode emits distinct `DUNEOS_DISPLAY_BL_*` macros in `board_config.h`.
  - Any `display` with `bl_pin >= 0` emits `CONFIG_DUNEOS_DRV_BACKLIGHT=y` in `sdkconfig.board`.
  - A board without the key gets mode `switch` and active-high, which is today's behaviour.
  - *Test:* `tools/dbt/tests/test_bspgen_backlight.py`. It regenerates into `tmp_path` and never reads `boards/*/sdkconfig.board` (LEG-38).
- [ ] AC2 — bspgen exits non-zero, with a message naming the key, when any of these appears:
  - an unknown `display.backlight` key (with a did-you-mean hint, as `validate_power` does);
  - an unknown `mode`;
  - a non-bool `active_low`;
  - an out-of-range `pwm_freq_hz` (Q4);
  - `pwm_freq_hz` without `mode: pwm`;
  - `backlight:` without `bl_pin >= 0`.
  - *Test:* `test_bspgen_backlight.py`, one case per refusal.
- [ ] AC3 — The two boards declare their modes, and bspgen runs clean on both.
  - `boards/m5stack-cardputer/board.yaml` declares `mode: pwm`.
  - `boards/lilygo-t-embed-cc1101/board.yaml` declares `mode: pulse` (Q1).
  - *Test:* a pytest that runs bspgen on both tracked `board.yaml` files into `tmp_path` and asserts the emitted mode macro.

**Kernel**
- [ ] AC4 — No ESP-IDF header outside the HAL.
  - `hal_pwm.h` declares no ESP-IDF type.
  - `hal_pwm.c` is the only new file that includes `driver/ledc.h`.
  - No new file under `kernel/duneos_kernel/src/` includes an ESP-IDF `driver/*.h`.
  - `arch.cmake` adds `hal_pwm.c` to SRCS only under `CONFIG_DUNEOS_DRV_BACKLIGHT`, and adds `esp_driver_ledc` to REQUIRES.
  - *Test:* `Grep` on the tree, plus `dbt port-inventory --check` passing with `docs/dev/port-inventory.md` updated.
- [ ] AC5 — The pure mapping works, and builds with `cc` alone.
  - Percent → duty: 0 → idle level; 100 → full; monotonic; inverted under `active_low`.
  - Percent → pulse step: any non-zero value gives at least step 1, and 100 → 16.
  - The pulse count between any two steps is correct, wrap-around included.
  - *Test:* `tests/host/test_backlight_level.c`, wired into `tests/host/Makefile`, passes in `make -C tests/host test`.
- [ ] AC6 — The node has a permission row.
  - `dev_node_perm("backlight0") == DUNEOS_PERM_FB`.
  - The row is in `test_dev_nodes` and the `/dev/backlight0` open path in `tests/host/test_fs_perm.c`, and in ADR 047's table.
  - *Test:* `make -C tests/host test` and `tools/dbt/tests/test_devfs_rows.py`.
- [ ] AC7 — The driver self-registers with `DUNEOS_DRIVER_REGISTER` and initialises before `fb0`.
  - `st7789_hw.c` no longer configures or writes the BL pin directly.
  - *Test:* `Grep` finds no `DUNEOS_DISPLAY_BL_PIN` in `st7789_hw.c` outside a call into the backlight driver.
- [ ] AC8 — `screen_power.c` turns the light off and on only through the backlight driver.
  - `panel_on()` restores the driver's current level.
  - *Test:* `Grep` finds no `duneos_hal_gpio_set_level(DUNEOS_DISPLAY_BL_PIN` in `screen_power.c`.
- [ ] AC9 — `drv_gpio.c` intercepts both `GPIOCHIP_SET_DIR` and `GPIOCHIP_SET_VALUE` on BL, so the pin's LEDC routing is never replaced by a GPIO write.
  - *Test:* code inspection plus board run AC21.
- [ ] AC10 — Both boards build with the backlight driver.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on the T-Embed.
  - The same build on the CardPuter is a delivery condition.
  - With `.duneos_board` set to a board without a display, the build also passes and contains neither `hal_pwm.c` nor `drv_backlight`.
  - *Test:* the build gate; `objdump -t`/`nm` of `build/*.elf` shows no `ledc_` symbols on the display-less board.
- [ ] AC11 — No export or ABI change.
  - `symbols.c` and `abi.h` are untouched, and `DUNEOS_ABI_VERSION` is unchanged (ADR 051 precedent: new ioctl, new node, no exported symbol).
  - *Test:* `git diff main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/abi.h` is empty.

**Userspace**
- [ ] AC12 — The pref parser accepts the right values.
  - `"10"`..`"100"` are accepted.
  - `""`, `"0"`, `"9"`, `"101"`, `"abc"`, `"50x"` and `" 50"` are rejected.
  - *Test:* `tests/host/test_backlight_pref.c` (or a section of an existing test file), in `make -C tests/host test`.
- [ ] AC13 — Splash restores the saved brightness before lighting the panel.
  - Splash reads `duneos_pref_get("brightness", …)` and applies a valid value with `BACKLIGHT_SET` before `gfx_open_mode`.
  - With no pref, no `/data` or no `/dev/backlight0`, it applies nothing and draws as before.
  - Splash permissions are unchanged (549 already holds FB and FS_READ).
  - *Test:* `Grep` order check in `apps/user/splash/splash.c`; `dbt buildall` builds splash for both boards.
- [ ] AC14 — Settings has a Brightness control.
  - It is listed only when `/dev/backlight0` opens and `BACKLIGHT_GET_INFO` reports `dimmable`.
  - Range 10–100 in steps of 10.
  - Each PREV/NEXT applies at once (live preview). VALIDATE saves with `duneos_pref_set("brightness", …)` and shows the existing "Saved" / "Not saved: …" status. BACK restores the level read on entry, unsaved.
  - *Test:* the pure parts (visibility rule, step and clamp, row text) live in `settings_model.c` and are covered in `tests/host/test_settings_model.c`.
- [ ] AC15 — Settings still builds within its limits.
  - `dbt buildall` builds Settings for both boards with no warning and symcheck clean.
  - Settings `.bss` stays at most 1024 B.
  - The new sizes are recorded in ROADMAP §4sexies in the SETTINGS-02 table format.
  - `tools/dbt/tests/test_pref_writers_need_fs_write.py` passes.

**Docs**
- [ ] AC16 — The new ADR records the decision.
  - `docs/adr/056-backlight-brightness.md` exists and covers: the node and permission bit, the percent scale, kernel ownership of BL, the three modes, the pref and its boot re-apply in splash, and why there is no ABI bump.
  - `docs/adr/README.md` lists it.
  - ADR 051 gets an addendum: wake restores the level, not on.
  - ADR 054 lists the `brightness` key.
- [ ] AC17 — The developer docs are updated.
  - `docs/dev/adding-a-board.md` documents `display.backlight`.
  - `docs/dev/kernel-internals.md` documents the driver and `/dev/backlight0`.
  - `docs/dev/sdk/graphics.md` documents the SDK helper.
  - A `docs/user` page mentions Settings → Brightness.
  - `CHANGELOG.md` has an entry.
  - The CLAUDE.md structure line for `display/` names the new driver.
- [ ] AC18 — The ROADMAP is updated.
  - The SETTINGS-04 item in §4sexies becomes `[~]` with links to the spec and ADR.
  - §6 "Pending board runs" gains a SETTINGS-04 row, `M + T`, listing AC20–AC24.
- [ ] AC19 — Gates: `python3 tools/dbt.py test` passes once the work is committed (index-reading tests).

**Board run (LEG-37, not done by the cycle)**
- [ ] AC20 — Each step is visibly distinct, with no flicker and no audible whine.
  - CardPuter: Settings → Brightness 10, 50, 100.
  - T-Embed: Settings → Brightness 10, 30, 60, 100.
- [ ] AC21 — CardPuter: set 30% and save. Then launch gfx_demo, a `libst7789` app whose init writes BL 0 then 1: the panel stays at 30% and is not full and not black.
- [ ] AC22 — Both boards: set 30% and save, then wait for screen-off (60 s). A key, detent or button wakes the panel at 30%, not 100%.
- [ ] AC23 — Both boards: set 30%, save, then reboot. The splash already shows at 30%, with no 100% flash on the CardPuter; on the T-Embed a brief 100% over black before splash is expected (ADR 056). After erasing `userdata`, boot shows 100%.
- [ ] AC24 — Both boards: no `alloc`/`ENOMEM`/canary in `klog`.
  - Record the `duneos_pwr` stack high-water mark.
  - Record CardPuter `/board.info` `heap_free` before and after, at most 1 KiB lower than main.

## Out of scope

- Generated files `boards/*/{board_config.h,sdkconfig.board,partitions.csv,idf_target.txt}`. Fix the YAML or bspgen and re-run instead.
- `/dev/pwmchip0` and `PERM_PWM` (ADR 021). `hal_pwm` is internal only.
- The `backlight` key in `/board.info` (SETTINGS-03).
- A shell `backlight` bin.
- Auto-brightness and wake locks (PWR-02/03).
- SLPIN on the CardPuter (ADR 051 rejects it).
- `symbols.c`, `abi.h` and `DUNEOS_ABI_VERSION`.
- `capability_map.py`.
- Persisting the screen-off timeout (a separate SETTINGS item).

## Risks

- **AW9364 driven as PWM.** If the T-Embed's BL really is an AW9364, PWM on its enable pin makes the steps cycle erratically. Q1 picks pulse mode, and only AC20 settles it.
- **`SET_DIR` on BL.** `gpio_set_direction` reconnects the pad to `SIG_GPIO_OUT` and silently detaches LEDC. `libst7789` calls it on every display app's open, so the intercept in AC9 is mandatory.
- **WHOLE_ARCHIVE linkage.** An unguarded `hal_pwm.c` drags in the LEDC component and its constructors on every board (see the `arch.cmake` comment). Gate the SRCS entry, not the REQUIRES entry.
- **`duneos_pwr` stack.** The 2560 B CardPuter stack now reaches an LEDC update, and pulse mode adds µs busy-waits plus an off-hold of more than 2.5 ms (use `osal_delay`, not `duneos_hal_delay_us`, past 1 ms). Measure in AC24, since `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is armed.
- **CardPuter RAM.** There is no PSRAM and about 50–80 KiB of kernel heap. The LEDC driver state must stay small; AC24 bounds it.
- **bspgen and boardgen drift (DUP-04).** New facts go through `board_facts.py`. `test_dup04_shared_board_macros.py` must stay green; apps need no new macro because they ask at runtime (ADR 024).
- **Splash running with no display driver** must not stall boot. A failed `open` is ignored.
- **`test_magic_literals`.** No pin or frequency literal in kernel or app C; values come from `board_config.h`.

## Open questions

- Q1 — How is the T-Embed backlight dimmed: AW9364 pulse counting (16 steps), plain LEDC PWM, or both selectable?
  Default: implement `pulse` and `pwm`, declare `mode: pulse` on the T-Embed (its `board.yaml` names the AW9364), and fall back to a one-line YAML switch to `pwm` if AC20 fails.
  Answer: implement `pulse` and `pwm`, declare `mode: pulse` on the T-Embed (its `board.yaml` names the AW9364), and fall back to a one-line YAML switch to `pwm` if AC20 fails. (default applied automatically)
- Q2 — Device placement: a new `/dev/backlight0`, an ioctl on `/dev/fb0` (absent on the CardPuter), or an ioctl on `/dev/input/event0` (next to the screen timeout)?
  Default: `/dev/backlight0` gated by FB. It is the only option present on both boards, and Settings and splash already hold FB.
  Answer: `/dev/backlight0` gated by FB. It is the only option present on both boards, and Settings and splash already hold FB. (default applied automatically)
- Q3 — Scale: percent 0–100, Linux-style `max_brightness`, or 0–255?
  Default: percent 0–100 (0 = off), with `hw_steps` exposed in GET_INFO. The UI minimum of 10 avoids a black-screen lockout.
  Answer: percent 0–100 (0 = off), with `hw_steps` exposed in GET_INFO. The UI minimum of 10 avoids a black-screen lockout. (default applied automatically)
- Q4 — PWM frequency and range.
  Default: `pwm_freq_hz` defaults to 1000, accepted range 100–20000. The CardPuter declares nothing; move to 256 Hz (M5GFX's value) if AC20 shows whine.
  Answer: `pwm_freq_hz` defaults to 1000, accepted range 100–20000. The CardPuter declares nothing; move to 256 Hz (M5GFX's value) if AC20 shows whine. (default applied automatically)
- Q5 — Perceptual (gamma) mapping, or linear duty?
  Default: linear. Revisit only if AC20 shows 10–50% indistinguishable.
  Answer: linear. Revisit only if AC20 shows 10–50% indistinguishable. (default applied automatically)
- Q6 — Who re-applies the pref at boot: splash, the launcher at every start, a one-shot init service, or the kernel reading `/data`?
  Default: splash. It runs first in every graphical profile, before the panel lights, and already has FS_READ and FB. ADR 054 rules out the kernel. Profiles without splash are headless and keep 100%.
  Answer: splash. It runs first in every graphical profile, before the panel lights, and already has FS_READ and FB. ADR 054 rules out the kernel. Profiles without splash are headless and keep 100%. (default applied automatically)
- Q7 — Pref key name: `brightness` or `display.brightness`?
  Default: `brightness`, flat like `theme`.
  Answer: `brightness`, flat like `theme`. (default applied automatically)
- Q8 — Settings placement: a row inside the read-only Display panel, or its own Brightness entry?
  Default: its own entry after Display, hidden when not dimmable (ADR 024: hide a panel whose source is absent).
  Answer: its own entry after Display, hidden when not dimmable (ADR 024: hide a panel whose source is absent). (default applied automatically)
- Q9 — Should `BACKLIGHT_SET` while the screen is off wake it?
  Default: no. The level is recorded and applied on wake (ADR 051: only input is activity).
  Answer: no. The level is recorded and applied on wake (ADR 051: only input is activity). (default applied automatically)
- Q10 — ABI bump for the new ioctl payload struct?
  Default: no bump, following the ADR 051 and ADR 042 precedent (new ioctl on a node, no exported symbol or ABI struct changed).
  Answer: no bump, following the ADR 051 and ADR 042 precedent (new ioctl on a node, no exported symbol or ABI struct changed). (default applied automatically)
