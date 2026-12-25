# ADR 067 — Wake locks and deep sleep: `/dev/power`, a wake pin per board, a pure ledger in the kernel

**Status:** Proposed · 2026-12-17 — accepted once PWR-03's board runs (ROADMAP §6) are recorded.

## Context

PWR-01 ([051](051-screen-idle-policy.md)) turns the screen off when nothing happens; nothing yet lets a board power itself down, and "hold the screen on" was left to a wake-locks item. A deep sleep ends in a reboot, so the design questions are who may ask for it, what must be true before it starts, and how a board that went to sleep is certain to wake. Two hazards shaped it: a T-Embed on battery has its reset button under the battery (BRICK-01), so a sleep with no working wake source is a brick; and the T-Embed's wake key is also its recovery pin.

## Decision

**A node, not exports.** `/dev/power` (priority 5, always compiled, `drv_power.c`) speaks four ioctls from `<duneos/pm_ioctl.h>`, values append-only: `PM_LOCK_ACQUIRE` and `PM_LOCK_RELEASE` (a `uint32_t` mask of `PM_LOCK_CPU` = 1<<0 and `PM_LOCK_DISPLAY` = 1<<1), `PM_GET_STATUS` (`pm_status_t`: counts, holders by name, screen state, wake pin, how this boot began) and `PM_SUSPEND` (`PM_SUSPEND_FORCE`, a timer in seconds, 0 for none, 86400 at most, the same ceiling as `screen_off_s`). Opening it needs the new `DUNEOS_PERM_POWER` (1u<<15, 32768): a row in `dev_node_perm()`, in [047](047-fs-read-and-device-bits-at-call-time.md)'s table and in `test_dev_nodes`. No export, no `symbols.c` row, `duneos_api_t` unchanged, `DUNEOS_ABI_VERSION` goes 21 to 22, because a new permission bit is a manifest-visible change — the node itself follows the precedent of [056](056-backlight-brightness.md). An exported pair would have needed an explicit release on app exit; a node needs none, because the lock belongs to the file descriptor and the supervisor closes the descriptors an app leaves open, whatever the exit. `esp_restart` stays ungated.

**Locks.** `power/pm_lock.c` is pure accounting (no SDK, no lock of its own; `pm.c` serialises). A holder is a slot with a name and a mask; a type counts once per holder however often it was taken, so the count is the number of holders; closing a holder releases everything it held; an unknown bit is `-EINVAL`. The ledger has 8 holders (the kernel takes two, an app one per open of the node); a 9th open fails `EMFILE`. Kernel code holds locks through an internal, unexported C API (`duneos/pm.h`: `duneos_pm_open/acquire/release/close`) with a holder name, and a failed open is a no-op for the caller, never an error of the resource.

- `PM_LOCK_DISPLAY` held: `screen_idle_tick()` never turns the screen off; input is decided exactly as before. On the last release the countdown restarts from the release time. Taking the lock while the screen is off does not light it: an app is not activity (051).
- `PM_LOCK_CPU` held: a `PM_SUSPEND` without `FORCE` fails `EBUSY` and one `klog_w` names every holder. It has no other effect until automatic light sleep exists.
- Kernel holders: `/dev/dsp` holds CPU from open to close (`dsp`); the MTP responder holds CPU for a session, from a successful OpenSession to CloseSession, bus reset or unplug (`mtp`, through a session hook on `mtp_t`, host-tested). Nothing in the kernel holds DISPLAY: music with the screen off is the battery-friendly case, and an app that wants the screen on takes DISPLAY itself.

**The deep-sleep sequence** (`duneos_pm_suspend`), in this order:

1. `pm_suspend_decide` (pure): `-EINVAL` for an unknown flag or a timer above the ceiling, `-ENOTSUP` when the board has no wake pin, `-EBUSY` when a CPU lock is held and `FORCE` is absent.
2. Wait for the wake pin to read inactive for 50 ms (the pin is only read: it is configured once at boot, because configuring it again would clear the interrupt of a wake key that is also a button, [069](069-event-driven-input-and-light-sleep.md)); if it is still active 5 s after the request the call fails `EBUSY` and the board stays awake. This is what lets Sleep be chosen with the key that wakes the board.
3. Flush and unmount `/sd` through the same path as the SD eject (`sd_admin_begin` + `duneos_vfs_sd_eject`). A missing or already ejected card is fine; a file left open or an MTP session refuses the sleep with `EAGAIN`, unless forced.
4. Arm the wake source through the HAL: the pin (with its RTC pull) and, when asked, the timer. Done after the card and before the panel, so a refusal leaves the screen on and the key readable (arming only sets the RTC pull and the sleep sources; ESP-IDF routes the pad to the RTC mux inside `esp_deep_sleep_start()`, and the HAL masks the key's button interrupt just before, so the change of mux is not taken for a press); if arming fails the card is remounted. A CPU lock taken during the pin wait or the unmount is looked at once more before arming: the call fails `EBUSY` and the card is remounted, best effort, so the system stays usable.
5. Panel off (`screen_power_panel_off`: `SLPIN` on the T-Embed, the backlight on the CardPuter), one `klog_i`, deep sleep.

All SDK sleep vocabulary lives in `arch/xtensa_esp32s3/hal/hal_sleep.c` behind `duneos/hal_sleep.h` (no `esp_` identifier in the header): `duneos_hal_sleep_arm_pin` (ext1 wake, RTC pull enabled, RTC peripherals and RTC slow memory kept powered), `duneos_hal_sleep_arm_timer`, `duneos_hal_sleep_enter` (noreturn), `duneos_hal_sleep_wake`. A board without `power.wake_pin` compiles the same HAL, whose sleep calls the linker then drops, and answers `ENOTSUP`. The RTC slow domain is kept on explicitly, so the klog ring (RAM-03) survives the sleep: the pre-sleep lines are readable after the wake.

**Wake is a reboot.** `duneos_platform_reset_cause()` gains `DUNEOS_RESET_DEEP_SLEEP`; the boot core logs `previous reset: deep sleep wake (pin N)` or `(timer)` at info level (it is not a fault), and `PM_GET_STATUS` reports `boot_wake`. The recovery-pin check in `init.c` is skipped for that reset reason only (`pm_recovery_check_skipped`, pure): a side key still down from the wake must not boot safe mode. Holding the key through a reset or a power-on still reaches safe mode, so deep sleep never makes a board unrecoverable.

**Wake pins are board data.** `board.yaml` `power.wake_pin: {pin, active_low}`, the shape of `recovery_pin`. bspgen refuses a pin outside the chip's RTC GPIOs (0-21 on the ESP32-S3), an unknown sub-key, a non-bool `active_low` and a chip with no sleep HAL, each naming `power.wake_pin`, and emits `DUNEOS_POWER_WAKE_PIN` and `DUNEOS_POWER_WAKE_ACTIVE_LOW` into the kernel's `board_config.h`. The RTC table lives in `board_facts.py`.

| Board | Wake pin | Why |
| --- | --- | --- |
| M5Stack CardPuter | GPIO0, G0 (BOOT), active low | The only real button the keyboard matrix leaves free. |
| LilyGO T-Embed CC1101 | GPIO6, side key, active low | A real button, not a strap pin; the recovery clash is removed by the skip above. |

**Why not the CardPuter's matrix.** Waking on the keys means ext1 "any low" on the column pins with the decoder address held, which would wake on the keys of one decoder output only, and only if the 74HC138 stays powered in deep sleep. Neither is verified, and a wrong guess is a board that does not wake. Not taken; a button is.

**Strap and recovery interactions.** GPIO0 is the strapping pin on both boards (the T-Embed's knob press): a pin held low at a reset that latches the straps enters ROM download mode. Deep-sleep wake is believed not to latch the straps; that belief is checked at the CardPuter board run, where G0 is the wake key, and the CardPuter has a reset button as the fallback. The T-Embed uses GPIO6 and never GPIO0. GPIO6 is also the recovery pin; the boot skips the recovery read after a deep-sleep wake only.

**Entry points.** The bin `power` (`status`, `sleep [-f] [-t <s>]`, `hold cpu|display`; the name and the Linux tools it was compared against are in [083](083-linux-userland-names-and-formats.md)) and a Settings "Sleep" panel, with a confirmation, the refusal reason on `EBUSY` (CPU lock or wake key held), `EAGAIN` (SD card in use) and `ENOTSUP`, and "Sleep anyway". No long-press gesture: the knob's long press is already `MENU`. No rail or peripheral power-down beyond the panel and the SD card (the T-Embed's `pwr_enable_pin` stays as the chip leaves it).

## Requirements kept for automatic light sleep (not implemented)

- The light-sleep policy reads the CPU lock count, and the HAL maps it to ESP-IDF's no-light-sleep PM lock once `CONFIG_PM_ENABLE` exists.
- Kernel acquire/release become ISR-safe (an input ISR holding the CPU during a scan): the ledger moves from a mutex to a spinlock.
- Further lock types (for example "max CPU frequency" against "no light sleep") take new mask bits, append-only.
- Wake sources other than the wake pin (input lines, UART RX, timer) join a registry the HAL arms before light sleep.
- The CDC / USB-Serial-JTAG drop in light sleep is handled by the USB driver holding `PM_LOCK_CPU` while a host is attached.

## Consequences

- `DUNEOS_PERM_POWER` is a new permission bit; the manifest of `power` and `settings` declares it. `abi.h` gains that bit (15, after main's FIRMWARE and NET_ADMIN) and DUNEOS_ABI_VERSION goes to 22; no export is added.
- `/dev/power` is one more driver in the device table; `DUNEOS_DEV_MAX_DRIVERS` is 40 since `main` raised it, and `test_devfs_table_fits.py` keeps the headroom.
- No new task: the suspend path runs on the caller's stack (the bin's or Settings'), as `/dev/sdctl` does.
- A leaked display lock keeps the screen on and drains the battery. Mitigations: release on close, `power status` names the holders, the `POWER` bit.
- **Resident RAM.** Deep sleep costs about 2.4 KB of internal RAM on an ESP32-S3, and most of it cannot be removed: `esp_deep_sleep_start()` runs with the flash cache off, so ESP-IDF places its whole path in IRAM unconditionally (`FORCE_IRAM_ATTR` and `IRAM_ATTR` in the source, not a Kconfig choice). Measured in the link maps of the CardPuter and the T-Embed: `sleep_gpio` 594 B (the pad isolation), `esp_ipc_isr` 518 B + 50 B (it stalls the second core), `sleep_modes` 416 B, `rtc_sleep` 244 B, `regi2c_ctrl` 158 B, `clk_utils` 112 B, about 110 B of `.bss`/`.data` in those files, and the ledger's 227 B in `pm.c`. Two things were taken back: `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=n` (the light-sleep CPU retention that nothing starts; `sleep_cpu` and `rtc_cntl_hal`, 213 B of IRAM and `.bss`) and a byte-wide ledger (305 B to 227 B). Both boards end 352 B lower than before. The remaining bytes are the price of the feature, paid only by a board that declares a wake pin: with none, nothing calls the HAL's sleep functions and the linker drops them. Heap start on 2026-12-24, with against without this change: CardPuter 2752 B higher (measured 2026-12-25 on the second train, with the 8-holder ledger; the 2416 B figure predates the ESP-IDF 6.1.1 sleep path, whose `sleep_modes` and `esp_ipc_isr` share and the 6.1.1 `.bss` grew, not this change's code), T-Embed 2400 B, M5Stack Core 232 B, Guition (ESP32-P4) 240 B, the last two being the ledger. The owner accepted the cost on 2026-12-23, provided WiFi and the launcher still work together on the CardPuter.
- A forced sleep during an MTP transfer leaves the host's copy incomplete. That is the user's explicit choice (`-f`).

## Alternatives considered

- **Exported `duneos_pm_lock_acquire/release` and `duneos_suspend`:** an ABI bump, and a lock that outlives a crashed app unless every exit path releases it.
- **Waking on the CardPuter matrix:** see above.
- **The first draft's order (panel off, then the card, then arming last):** a refusal would leave the panel dark and the card unmounted on a board that stays awake, and arming first would leave the key on the RTC mux.
- **A sleep gesture on the wake button:** it conflicts with the knob's `MENU` long press.
