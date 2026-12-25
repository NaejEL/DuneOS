Status: APPROVED (owner, 2026-12-17)
Blocking questions: none
Files scope: sdkconfig.defaults, tools/duneos-bspgen.py, tools/dbt/tests/**, tests/host/**, docs/dev/**, arch/riscv32/arch.cmake, arch/riscv32/hal/**, specs/SPEC-pwr-03-sleep-and-wake-locks.md, kernel/duneos_kernel/src/power/**, kernel/duneos_kernel/include/duneos/pm*.h, kernel/duneos_kernel/include/duneos/screen_idle.h, kernel/duneos_kernel/include/duneos/hal_sleep.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/src/init.c, kernel/duneos_kernel/src/sd_admin.c, kernel/duneos_kernel/src/drivers/audio/drv_i2s.c, kernel/duneos_kernel/src/drivers/usb/mtp.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c, kernel/duneos_kernel/src/drivers/display/drv_fb_st7789.c, kernel/duneos_kernel/src/drivers/backlight/**, kernel/duneos_kernel/Kconfig, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_sleep.c, arch/xtensa_esp32s3/arch.cmake, kernel/duneos_boot/duneos_boot.c, kernel/duneos_kernel/include/duneos/platform.h, kernel/duneos_kernel/include/duneos/dev_driver.h, platform/esp_idf/duneos_entry/platform.c, kernel/duneos_kernel/sources.cmake, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/capability_map.py, tools/dbt/tests/**, tests/host/**, boards/m5stack-cardputer/board.yaml, boards/lilygo-t-embed-cc1101/board.yaml, profiles/*.yaml, apps/system/bin/power/**, apps/user/settings/**, docs/adr/051-screen-idle-policy.md, docs/adr/063-*.md, docs/adr/README.md, docs/dev/**, docs/user/**, ROADMAP.md, CLAUDE.md, .github/workflows/ci.yml, CHANGELOG.md, mkdocs.yml, kernel/duneos_kernel/include/duneos/mtp.h, tools/dbt/magic.py, project/port-inventory.md, project/roadmap/*.md, docs/adr/047-*.md, docs/adr/067-*.md, docs/adr/083-*.md, profiles/groups/cli-core.yaml, tools/dbt/capabilities.py, tests/board/pwr-03-ram.yaml
Depends on: none
Priority: 2
Delivered when: the board runs AC21-AC24 pass on the M5Stack CardPuter and the LilyGO T-Embed CC1101, flashed from the PR branch, and are recorded in the PR and ROADMAP.md §6. Every wake by button needs the owner's hands. On the T-Embed, whose reset button sits under the battery, the first sleep is a timer-backed `power sleep -t 30` (AC22). A button-only sleep is tried there only after the button wake has been seen to work under the timer safety net.
Verified: factory-run-20261223-073149

# SPEC — pwr-03-sleep-and-wake-locks: deep sleep with a wake button, and wake locks (Finished Xtensa product, item 2)

## Owner's answers (2026-12-17)

Every open question takes its Default: **Q1** G0 on the CardPuter, GPIO6 (side key) on the T-Embed, the matrix option recorded as not taken. **Q2** the recovery check is skipped on a deep-sleep wake reset reason only. **Q3** (a): `/dev/power` with ioctls, the lock tied to the fd, no export. **Q4** `EBUSY` naming the holders, `PM_SUSPEND_FORCE` / `power sleep -f`, Settings "Sleep anyway". **Q5** the countdown restarts at the last release, acquiring while the screen is off does not light it. **Q6** `/dev/dsp` holds CPU from open to close, MTP holds CPU for the session, no kernel path holds DISPLAY. **Q7** bin `power` and a Settings action "Sleep", no long-press gesture. **Q8** ABI 18 (orchestrator ruling: the new bit 15 bumps `DUNEOS_ABI_VERSION`; the new bit and node are recorded in the CHANGELOG `[Unreleased]` section). **Q9** no rail handling. **Q10** 86400 s.

## Context

`ROADMAP.md:1897-1906` lists power management in the "Finished Xtensa product" milestone. PWR-01 (screen off when idle, ADR 051) is delivered, with its board run open. PWR-02 (automatic light sleep) is blocked by polled input. This spec covers:
- **PWR-03**: "a 'sleep' menu entry / button = deep sleep, wake on an RTC GPIO; wake is a reboot. The CardPuter's matrix keyboard cannot wake the chip, a dedicated button can".
- **wake locks** (`PM_LOCK_CPU`, `PM_LOCK_DISPLAY`), moved from Phase 31 (`ROADMAP.md:2262-2268`).

What exists:
- **Screen idle** (ADR 051):
  - Pure state machine `kernel/duneos_kernel/src/power/screen_idle.c`. `screen_idle_tick()` turns OFF once `now - last_ms >= timeout_s*1000` (`:61-70`).
  - The `duneos_pwr` task (`power/screen_power.c:59-83`, 250 ms tick, 2560/3072 B stack, `:18-28`) applies `panel_off`/`panel_on` (`:41-57`): `drv_fb_st7789_set_sleep()` on the T-Embed, `backlight_screen_off/on()` on the CardPuter.
  - ADR 051 "Consequences": "A continuously drawing app is turned off like any other; 'hold the screen on' belongs to the wake-locks item."
- **No sleep code at all.** `git grep` finds no `esp_sleep`, `ext0`, `ext1` or `rtc_gpio` under `kernel/`, `arch/`, `apps/` or `sdk/`. `CONFIG_PM_ENABLE` is not set.
- **Reboot path.** `esp_restart` is exported with no permission (`symbols.c:455`). The `reboot` bin calls it (`apps/system/bin/reboot/reboot.c`). Settings has a confirmed "Restart" action (`apps/user/settings/settings.c:63`, `:752-753`, `:1003-1005`).
- **Buttons.**
  - CardPuter: the only input is the 74HC138 matrix (`board.yaml:161-166`, rows through the decoder on GPIO 8/9/11, columns 13/15/3/4/5/6/7). There is no `buttons:` section. The user docs name a **G0** (BOOT) button (`docs/user/flashing.md:216`, `:231`).
  - T-Embed: knob press on GPIO0, the strap pin (`board.yaml:259-266`), and side key on GPIO6 (`:267-270`). GPIO6 is also the `recovery_pin` (`:309-311`), read by `init.c:29` `recovery_pin_held()` and used at `init.c:179`.
  - On the ESP32-S3, RTC-capable GPIOs are 0-21, so GPIO0 and GPIO6 qualify. That is chip data, not repo data, and is confirmed at the board run.
- **Reset reasons** are printed by `log_previous_reset()` in `kernel/duneos_boot/duneos_boot.c`, from `duneos_platform_reset_cause()` (`platform/esp_idf/duneos_entry/platform.c`, the ESP-IDF `esp_reset_reason()` switch) since Phase 28.5. The klog ring lives in RTC SLOW memory (RAM-03, CLAUDE.md).
- **Permissions.** Bits 0-12 are used (`abi.h:80-92`). New bits are listed in `tools/dbt/capability_map.py:35-37`, `tests/host/test_fs_perm.c:340-342` and `docs/dev/sdk/app-manifest.md:151`. Device nodes map to bits in `fs_perm.c` (ADR 047).
- **Precedent for the node.** ADR 056 ("a new ioctl on a new node, no exported symbol"): no export and no `duneos_api_t` change. The ABI still bumps to 18 (Q8, AC11), because the new permission bit 15 is manifest-visible, as `abi.h` v6 did for a new bit.
- **Fd lifetime.** The supervisor closes the fds an app leaves open when it exits (`supervisor.c:1119`), whatever the exit.
- **Natural lock holders.**
  - `/dev/dsp` open and close (`drv_i2s.c:35`, `:60`).
  - MTP session open and forget (`mtp.c:495`, `:229`).
- **Hazards from CLAUDE.md that apply.**
  - BRICK-01 and the owner's memory: a T-Embed on battery cannot be reset without disassembly.
  - LEG-37: a two-board run is needed when runtime paths change.
  - RAM: the CardPuter has no PSRAM and about 25-80 KiB of free heap.

## Scope

1. **Wake source per board.**
   - A new optional `board.yaml` key `power.wake_pin: {pin, active_low}`, the same shape as `recovery_pin`.
   - bspgen refuses a pin outside the target's RTC-capable range (0-21 on esp32s3), naming the key. It emits `DUNEOS_POWER_WAKE_PIN` and `DUNEOS_POWER_WAKE_ACTIVE_LOW` into the kernel's `board_config.h`.
   - Defaults (Q1): CardPuter `pin: 0` (G0, active low); T-Embed `pin: 6` (side key, active low).
   - A board without the key cannot deep sleep.
2. **Deep sleep entry ("suspend").** One kernel path, reached by an ioctl on the power node (point 4), does in this order:
   1. refuse when no wake pin is configured;
   2. refuse when a CPU lock is held, unless forced (Q4);
   3. wait for the wake pin to read inactive;
   4. turn the panel off as PWR-01 does;
   5. flush and unmount the SD card so no FAT write is in flight;
   6. log one klog line;
   7. arm the wake pin, with its RTC pull, plus an optional timer;
   8. enter deep sleep.
   Implemented order (ADR 067): wait for the pin (3), flush and unmount the card (5), arm the wake source (7), then the panel goes off (4) and the chip sleeps (8), so a refusal leaves the screen on and the key readable.
   It does not return on success. All ESP-IDF sleep vocabulary lives behind a new `duneos/hal_sleep.h` with an `arch/xtensa_esp32s3/hal/hal_sleep.c` implementation (ADR 009/019).
3. **Wake is a reboot.**
   - The next boot prints `previous reset: deep sleep wake` with the cause (pin or timer) from `log_previous_reset()` in the boot core; `duneos_platform_reset_cause()` gains `DUNEOS_RESET_DEEP_SLEEP`.
   - The recovery-pin check (`init.c:179`) is skipped when the reset is a deep-sleep wake (Q2), so a side key still held from the wake does not boot safe mode.
4. **Wake locks through a device node** (Q3, default `/dev/power`).
   - ioctls in a new `duneos/pm_ioctl.h`, append-only:
     - `PM_LOCK_ACQUIRE` and `PM_LOCK_RELEASE`, taking a `uint32_t` mask of `PM_LOCK_CPU` (1<<0) and `PM_LOCK_DISPLAY` (1<<1);
     - `PM_GET_STATUS`: per-type counts, the screen state, the wake pin and whether this boot was a deep-sleep wake;
     - `PM_SUSPEND`: flags `PM_SUSPEND_FORCE`, and a timer in seconds, 0 for none.
   - A lock belongs to the fd. Acquiring twice on one fd is idempotent. `close()`, and so any app exit (`supervisor.c:1119`), releases it.
   - Kernel code holds locks through an internal C API with a holder name (`"dsp"`, `"mtp"`), not exported.
5. **Lock semantics now.**
   - `PM_LOCK_DISPLAY` held → `screen_idle` never turns the screen off. On the last release the countdown restarts from the release time. Acquiring while the screen is off does not light it (Q5).
   - `PM_LOCK_CPU` held → `PM_SUSPEND` without `FORCE` fails with `EBUSY` and logs each holder's name. It has no other effect until PWR-02.
6. **Kernel holders** (Q6):
   - `/dev/dsp` holds `PM_LOCK_CPU` from open to close.
   - The MTP responder holds `PM_LOCK_CPU` from OpenSession until CloseSession, bus reset or unplug.
   - Nothing holds `PM_LOCK_DISPLAY` by default.
7. **Permission.**
   - A new bit `DUNEOS_PERM_POWER` (1u<<15) gates opening the power node.
   - It gets a row in `fs_perm.c`, in ADR 047's table and in `test_dev_nodes`, and an entry in `capability_map.py`, the app-manifest doc table and `test_fs_perm.c`'s names table.
   - `esp_restart` stays ungated (out of scope).
8. **User entry points** (Q7):
   - A new bin `power` with `status`, `sleep [-f] [-t <s>]` and `hold cpu|display`. `hold` keeps the lock until the command is stopped. It is a test and inhibit tool, and Ctrl-C releases.
   - Settings gains a "Sleep" action beside "Restart", with the same confirmation. It shows the refusal reason when the kernel answers `EBUSY`, `EAGAIN` (the SD card cannot be unmounted) or `ENOTSUP`. "Sleep anyway" is offered only where forcing overrides the refusal: `EBUSY` with CPU locks held, and `EAGAIN`.
   - Both manifests declare `POWER`, and `power` also declares `FS_READ` (bin args).
   - Both bench boards' profiles carry `power` in `apps_flash`.
9. **Requirements kept for PWR-02** and recorded in the ADR. Not implemented here:
   - the light-sleep policy reads the CPU lock count, and the HAL maps it to ESP-IDF's no-light-sleep PM lock once `CONFIG_PM_ENABLE` exists;
   - kernel acquire/release become ISR-safe (an input ISR holding the CPU during a scan);
   - further lock types (for example "max CPU frequency" against "no light sleep") take new mask bits, append-only;
   - wake sources other than the wake pin (input lines, UART RX, timer) join a registry the HAL arms before light sleep;
   - the CDC/USB-Serial-JTAG drop in light sleep is handled by the USB driver holding `PM_LOCK_CPU` while a host is attached.
10. **Docs in sync.**
    - A new ADR (063, or the next free number): kernel placement, node against exports, lock semantics, deep-sleep sequence, wake pins per board and why the CardPuter matrix is not used, PWR-02 requirements.
    - An ADR 051 addendum: the display lock.
    - `docs/adr/README.md`.
    - `docs/dev/adding-a-board.md` "Power": `wake_pin`. `docs/dev/kernel-internals.md`. `docs/dev/sdk/app-manifest.md`: the `POWER` bit.
    - A user page: how to sleep and which button wakes each board.
    - `ROADMAP.md`: PWR-03 and wake-lock rows, §6 board runs.
    - No internal ID in `docs/dev` or `docs/user`.

## Acceptance criteria

- [ ] AC1 — `board.yaml` key. `tools/dbt/tests/test_bspgen_power.py` regenerates into `tmp_path` (no gitignored file read, LEG-38) and asserts:
  - `power: {wake_pin: {pin: 0, active_low: true}}` emits `#define DUNEOS_POWER_WAKE_PIN 0` and `#define DUNEOS_POWER_WAKE_ACTIVE_LOW 1`;
  - `pin: 22`, an unknown sub-key and a non-bool `active_low` each fail with a message naming `power.wake_pin`;
  - no key emits neither define.
  - Both bench boards declare the Q1 values.
- [ ] AC2 — `kernel/duneos_kernel/include/duneos/pm_ioctl.h` defines `PM_LOCK_CPU` = 1u<<0, `PM_LOCK_DISPLAY` = 1u<<1, the four ioctls, the status struct and `PM_SUSPEND_FORCE`. A `_Static_assert` pins the status struct size. Values are documented as append-only.
- [ ] AC3 — The pure lock accounting, `power/pm_lock.c` (no ESP-IDF, no FreeRTOS), is host-tested by a new `tests/host/test_pm_lock.c`:
  - acquire on one holder twice counts once;
  - release of a type not held is a no-op returning 0;
  - counts never go negative;
  - closing a holder releases every type it held;
  - an unknown mask bit → `-EINVAL`;
  - 1000 acquire/release cycles from 8 holders end at zero.
- [ ] AC4 — Display lock in the idle policy. `tests/host/test_screen_idle.c` gains cases that pass:
  - with the display lock held, `screen_idle_tick()` returns `SCREEN_IDLE_NO_CHANGE` at 10× the timeout;
  - after the release at time T, `SCREEN_IDLE_TO_OFF` comes at exactly T + timeout and not before;
  - acquiring while OFF returns no transition;
  - input events are decided exactly as before while the lock is held (the existing swallow cases pass unchanged).
- [ ] AC5 — The suspend decision is pure and host-tested:
  - no wake pin → `-ENOTSUP`;
  - CPU count > 0 without `FORCE` → `-EBUSY`;
  - with `FORCE` → proceed;
  - a timer above the documented maximum → `-EINVAL`.
  - The kernel path logs one `klog_w` naming every CPU-lock holder on `EBUSY`. This is reviewed, and seen at AC23.
- [ ] AC6 — Wake pin release.
  - Suspend starts only after the wake pin has read inactive for at least 50 ms.
  - If it is still active 5 s after the request, the call fails `-1`/`EBUSY` and the board stays awake.
  - Reviewed, and seen at AC21: choosing Sleep with the knob on the T-Embed does not wake at once.
- [ ] AC7 — The sequence before sleep, reviewed in the PR and checked at AC21/AC22:
  - `/sd` is flushed and unmounted through the same path as the SD eject (`sd_admin.c`), so a file written just before sleep is intact after wake;
  - then the panel is turned off: `drv_fb_st7789_set_sleep(true)` on the T-Embed, `backlight_screen_off()` on the CardPuter;
  - then deep sleep is entered with only the wake pin, plus the timer when asked, armed.
- [ ] AC8 — HAL seam:
  - `kernel/duneos_kernel/include/duneos/hal_sleep.h` contains no `esp_` identifier (`grep -c 'esp_' hal_sleep.h` is 0);
  - `arch/xtensa_esp32s3/hal/hal_sleep.c` implements it inside the arch triple guard (`arch.cmake`);
  - no file under `kernel/duneos_kernel/src/power/` includes `esp_sleep.h` or `driver/rtc_io.h`;
  - a board without `DUNEOS_POWER_WAKE_PIN` links with no sleep code reached (every board in CI's kernel matrix builds).
- [ ] AC9 — Boot after wake:
  - the boot core's `log_previous_reset()` prints `previous reset: deep sleep wake (pin N)` or `(timer)`;
  - the recovery-pin check is skipped for that reset reason only. This is a pure predicate on the reset reason, host-tested;
  - `PM_GET_STATUS` reports the boot as a wake.
- [ ] AC10 — Permission:
  - `abi.h` gains `DUNEOS_PERM_POWER (1u << 15)`;
  - `fs_perm.c` maps the power node to it;
  - `test_fs_perm.c` `test_dev_nodes` and the names table carry it;
  - `tools/dbt/tests/test_devfs_rows.py` passes, and `capability_map.py` lists bit 15;
  - an app without the bit gets `-1`/`EACCES` on open. Host test.
- [ ] AC11 — ABI (Q8): no row is added to `symbols.c` and `duneos_api_t` is unchanged. `git diff origin/main -- kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/include/duneos/api.h` is empty. `DUNEOS_ABI_VERSION` becomes 18 by orchestrator ruling, and the `abi.h` change is limited to the version, the new bit 15 and their comments.
- [ ] AC12 — Kernel holders:
  - opening `/dev/dsp` raises the CPU count by one and closing it lowers it;
  - an MTP OpenSession raises it until CloseSession, bus reset or unplug;
  - both are shown by `power status` (holders `dsp`, `mtp`) at AC23. The MTP part is also host-tested if `mtp.c`'s existing host harness can stub the hook.
- [ ] AC13 — The bin `apps/system/bin/power` exists. Its manifest declares `POWER` and `FS_READ` (`tools/dbt/tests/test_bin_args_need_fs_read.py` passes):
  - `power status` prints the counts, the holder names, the wake pin and whether this boot was a wake;
  - `power sleep` exits non-zero with the kernel's reason on refusal;
  - `power hold display` keeps the lock until Ctrl-C or `kill`, and leaves at a safe point (ADR 060).
  - Both bench profiles list it in `apps_flash`, and `dbt system check` passes for them.
- [ ] AC14 — Settings: a "Sleep" action sits next to "Restart" (`settings.c:63`, `:752`), with a confirmation. On `EBUSY`, `EAGAIN` or `ENOTSUP` it shows the reason and stays in Settings. The manifest declares `POWER`.
- [ ] AC15 — RAM: no new task is created. The PR records CardPuter boot `heap_free` from `/board.info` for `origin/main` and the branch, and the drop is ≤ 512 B. The stack the suspend path runs on (caller task or `duneos_pwr`) is stated in the PR with its measured high-water mark (LEG-37).
- [ ] AC16 — Builds: `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for both bench boards and every board in CI's kernel matrix. `python3 tools/dbt.py buildall` passes.
- [ ] AC17 — Gates: `python3 tools/dbt.py test` is green and the pytest count floor is not lowered.
- [ ] AC18 — The new ADR records:
  - why it is a node and not exports;
  - lock semantics, including release on close;
  - the deep-sleep sequence;
  - each board's wake pin, and why the CardPuter matrix is not used (Q1);
  - the strap-pin and recovery-pin interactions;
  - the PWR-02 requirements of Scope 9 as a list.
  `docs/adr/README.md` lists it, and ADR 051 has a display-lock addendum.
- [ ] AC19 — User and dev docs:
  - `docs/user/`: how to sleep (Settings, `power sleep`) and which button wakes each board;
  - `docs/dev/adding-a-board.md` "Power": `wake_pin`;
  - `docs/dev/sdk/app-manifest.md`: bit 15;
  - `docs/dev/kernel-internals.md`;
  - none of these carries an internal ID.
- [ ] AC20 — `ROADMAP.md`: the PWR-03 and wake-lock rows link this spec, and §6 lists AC21-AC24.
- [ ] AC21 — Board, CardPuter, owner's hands:
  - Settings → Sleep → confirm: the screen goes dark and the board stops answering on USB;
  - pressing G0 wakes it, the boot reaches the launcher normally (not ROM download mode, not safe mode), and `klog` shows the deep-sleep wake line;
  - repeat with `power sleep` from the USB shell.
  - With a file written to `/sd` just before sleeping, the file is intact after wake.
- [ ] AC22 — Board, T-Embed, owner's hands, in this order:
  1. `power sleep -t 30`: the board wakes by itself after about 30 s, and klog shows `(timer)`;
  2. `power sleep -t 120`, then press the side key before the timer: it wakes, klog shows `(pin 6)`, and the boot is normal (not safe mode) even with the key held about 1 s;
  3. only then `power sleep` with no timer, woken by the side key.
- [ ] AC23 — Board, both:
  - with `power hold display` running, the screen stays lit past twice `screen_off_s`; after Ctrl-C it goes dark `screen_off_s` later;
  - with a PC holding an MTP session, or `/dev/dsp` open (`tone` or `audio_player`), `power sleep` refuses with `EBUSY` and names the holder, and `power sleep -f` proceeds.
- [ ] AC24 — Board, both: PWR-01's behaviour is unchanged with no lock held. The screen goes dark 60-62 s after the last input, and the waking input is swallowed.

## Out of scope

- PWR-02 (automatic light sleep, `CONFIG_PM_ENABLE`, tickless idle) and the input-ISR rewrite (Phase 31). Only the requirements are recorded (Scope 9).
- A dedicated hardware "sleep" gesture, such as a long press of the wake button (Q7). The knob's long press is already `MENU` (`board.yaml:263-266`).
- Automatic deep sleep after a long idle.
- Rail and peripheral power-down beyond the panel and the SD card. For example, the T-Embed's `pwr_enable_pin` GPIO15 and the CC1101 (Q9).
- Gating `esp_restart`/`reboot` behind the new bit.
- bspgen-generated files: they are regenerated, never hand-edited.
- Moving `INPUT_GET/SET_SCREEN_OFF_S` (ADR 051) off the input node.

## Risks

- **Bricking the T-Embed.** If the wake pin fails to wake (wrong RTC pull, wrong level), a battery-powered T-Embed sleeps until its battery dies. Its reset needs disassembly. Mitigations:
  - suspend refuses without a configured wake pin (AC5);
  - the first runs are timer-backed (AC22);
  - the RTC pull for an active-low pin is enabled in the HAL.
- **Strap pin GPIO0** (CardPuter G0, T-Embed knob). The ESP32-S3 datasheet's strapping section lists the resets that latch the straps, and deep-sleep wake is believed not to be among them. That is not verified in this repo. If it is wrong, a G0 still held at wake boots ROM download mode. AC21 checks it. The fallback on the CardPuter is the reset button, which it has.
- **Recovery pin = side key on the T-Embed.** Without Scope 3's skip, a wake by the side key held past `init.c:179` boots `/init.yaml.safe`. AC9 and AC22 cover this.
- **FAT corruption.** Sleeping with an SD write in flight or a dirty FAT. AC7 requires the eject path. A forced sleep during an MTP transfer leaves the host's copy incomplete. That is the user's explicit choice (`-f`).
- **Stack (LEG-37).** The suspend sequence (SD unmount, panel `SLPIN`, klog) may run on a small bin task stack. AC15 asks for the measured high-water mark. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed.
- **klog across wake.** The RAM-03 ring in RTC SLOW memory survives only if that power domain stays on in deep sleep. Otherwise the pre-sleep lines are lost, and the post-wake reset line is the only trace. The ADR records which.
- **Leaked locks.** A display lock held by a buggy app keeps the screen on and drains the battery. The mitigations are release on close, `power status` naming holders, and the `POWER` bit. A CPU lock has no effect beyond refusing a non-forced sleep until PWR-02.
- **Device table at 16** (`dev_driver.h:30`, raised to 20 by this work). `/dev/power` takes one more slot. The boot klog must show `/dev/power registered` and no `driver table full` line on both boards.
- **ABI coordination.** If the 24.12 spec or another change bumps `DUNEOS_ABI_VERSION` and this one adds an export (Q8 b), two branches may claim the same number. Under the defaults neither bumps.

## Open questions

- Q1 — Wake pin per board.
  - CardPuter: (a) G0 (GPIO0, BOOT). (b) The matrix through ext1 "any low" on the column pins with the decoder address held, which would wake on the keys of one decoder output only, if the decoder stays powered in deep sleep; unverified.
  - T-Embed: (a) side key GPIO6, with the recovery check skipped on a wake. (b) Knob GPIO0, the strap pin.
  Default: G0 on the CardPuter and GPIO6 on the T-Embed. Each is a real button. GPIO6 avoids the strap question, and Scope 3 removes the recovery clash. The matrix option is recorded in the ADR as not taken.
- Q2 — Recovery check on a deep-sleep wake.
  Default: skipped for that reset reason only. Safe mode stays reachable by holding the key during a reset or power-on.
- Q3 — API shape. (a) A device node `/dev/power` with ioctls, lock tied to the fd, no export, the ADR 056 precedent. (b) Exported functions (`duneos_pm_lock_acquire/release`, `duneos_suspend`), which need `DUNEOS_ABI_VERSION` 9 and explicit release on app exit.
  Default: (a). Automatic release on any exit, and no export. Node name `/dev/power`.
- Q4 — A sleep request while a CPU lock is held.
  Default: refuse with `EBUSY` naming the holders. `PM_SUSPEND_FORCE` (`power sleep -f`) overrides. Settings offers "Sleep anyway" after a refusal.
- Q5 — Display lock details.
  Default: the countdown restarts at the last release. Acquiring while the screen is off does not light it, because an app is not activity (ADR 051).
- Q6 — Which kernel paths hold which lock. The PO's examples were "audio playback holds display/cpu" and "MTP transfer holds cpu".
  Default: `/dev/dsp` holds CPU from open to close. MTP holds CPU for the session. No kernel path holds DISPLAY: music with the screen off is the battery-friendly case, and an app that wants the screen on takes DISPLAY itself.
- Q7 — User entry points and naming.
  Default: a bin named `power` (`sleep` is taken by the POSIX utility name) and a Settings action named "Sleep". No hardware long-press gesture now, because it conflicts with the knob's `intent_long: MENU`.
- Q8 — ABI version.
  Default: ABI 18 by orchestrator ruling (the text said unchanged). The new node and no export follow the ADR 056 precedent; the new bit 15 is what bumps it. The CHANGELOG records the new bit.
- Q9 — Power rails in deep sleep. The T-Embed's `pwr_enable_pin` (GPIO15) feeds the CC1101, LEDs, IR and amp.
  Default: no rail handling in this spec. The pin's state in sleep is whatever the chip does by default, and the owner's current measurement, if any, decides a follow-up.
- Q10 — Maximum `PM_SUSPEND` timer.
  Default: 86400 s, the same ceiling as `screen_off_s` (`screen_idle.h:15`).

## Orchestrator ruling after the merge with main (2026-12-23) — changes requested
1. **The RISC-V kernels do not link.** `duneos_hal_sleep_wake` is undefined on guition-jc4880p443c (called from `pm.c:49` and `duneos_boot.c:60`): `arch/riscv32/arch.cmake` never lists a sleep HAL. The defect predates the merge (18fff093 has it too).
   - Every architecture that compiles the kernel provides the whole of `hal_sleep.h`.
   - No RISC-V board declares a wake pin today, so deep sleep there is refused with a clear error (`-ENOTSUP`, and `power sleep` says why), and `duneos_hal_sleep_wake` reports "no sleep wake". Compile the portable file only if it builds and its behaviour on the ESP32-P4 can be argued from ESP-IDF's sources; otherwise a small RISC-V file that refuses. Never let a board without a proven wake source go to sleep.
   - Both RISC-V boards (`guition-jc4880p443c`, `esp32c3-devkitc`, and `esp32p4-devkitm`) and every Xtensa board build. dbt reads the board from `.duneos_board`: for this spec the builder and the verifier may write that untracked file, and put `m5stack-cardputer` back at the end.
2. **A gate that would have caught it:** a test that reads the git index and fails when an `arch/*/arch.cmake` that builds the kernel provides no definition of a function the neutral code calls from `hal_sleep.h`. Show it red on f09d344b.
3. ABI: 18 on this branch; it will be renumbered at merge. Do not touch it.
Board runs are the orchestrator's. No sleep test runs on the T-Embed without the owner present.

## Headless board runs (orchestrator, 2026-12-23), tree 5423951b — changes requested on RAM
- CardPuter and T-Embed, default profiles: smoke 8/8 ×3 each; `power status` right (wake pin GPIO0 / GPIO6, no lock); `power hold display` keeps the screen on past the 60 s timeout and ends with 130 on an interrupt; the screen then goes off. Boot-stack margins 1112 B and 1176 B. No sleep was tried: the owner is away.
- **AC15 is not met.** CardPuter, same profile, WiFi up, main 4545f527 → this branch: internal free 124516 → 121552 (**−2964 B, bound 512**), total 371792 → 368912, largest block 63488 → 61440.
- **Where it goes** (link maps, 2686 B): ESP-IDF's sleep code in IRAM, 2272 B (`sleep_gpio` 594, `esp_ipc_isr` 518 + 40, `sleep_modes` 416, `rtc_sleep` 244, `rtc_cntl_hal` 176, `regi2c_ctrl` 158, `clk_utils` 112, `sleep_cpu` 21, `rtc_clk` 8, rest alignment); `pm.c` `.bss` 305 B; other sleep `.bss`/`.data` about 110 B.
Do, RAM being the owner's priority:
1. Bring the IRAM cost down. The board only ever enters deep sleep, never light sleep, so nothing that serves light sleep or a wake stub needs IRAM. Look first at the Kconfig choices ESP-IDF 6.0.1 offers for these files (read its Kconfig and linker fragments: GPIO reset workaround, sleep IRAM options, the IPC ISR), then at which call pulls each object in (`esp_sleep_pd_config`, `rtc_gpio_*`, …). A setting that moves code to flash must be argued safe: what runs with the cache off on the deep-sleep path stays in IRAM. No change in `third_party` or ESP-IDF.
2. `pm.c`: justify or shrink the 305 B.
3. State the figure per object, before and after, from the link maps, on the CardPuter and the T-Embed. If 512 B cannot be reached safely, say which bytes are irreducible and why: the bound is then the owner's to change.
4. Everything the last verification approved stays true. Board runs are the orchestrator's.

## RAM work (builder, 2026-12-23), tree 9936d80d plus this change
Link-map figures (`build-*/duneos.map`, `.iram0.text` / `.dram0.*` input sections, bytes). Before = the tree of 9936d80d, after = this change. "Stub" = the same tree with `hal_sleep.c` reduced to four empty functions, so no ESP-IDF sleep call reaches the link: it isolates what the feature adds.

| Object | Section | Stub | Before | After | Kept |
| --- | --- | --- | --- | --- | --- |
| `sleep_gpio` (`esp_sleep_isolate_digital_gpio`) | IRAM | 0 | 594 (T-Embed 566) | same | yes |
| `esp_ipc_isr` + `_port` + `_routines` | IRAM | 19 | 537 + 40 + 10 | same | yes |
| `sleep_modes` | IRAM | 0 | 416 | same | yes |
| `rtc_sleep` (`rtc_sleep_start`) | IRAM | 468 | 712 | same | yes |
| `regi2c_ctrl` | IRAM | 335 | 493 | same | yes |
| `clk_utils` | IRAM | 0 | 112 | same | yes |
| `rtc_cntl_hal` | IRAM | 0 | 176 | **0** | no |
| `sleep_cpu` | IRAM / DRAM | 0 | 21 / 16 | **0 / 0** | no |
| `sleep_modes`, `esp_ipc_isr`, `touch_sens_hal`, `sleep_uart`, `regi2c`, `sleep_console` | DRAM | 152 | 259 | same | yes |
| `pm.c` statics | DRAM | n/a | 305 | **227** | smaller |

The two boards give the same figures (the T-Embed's `sleep_gpio` is 28 B smaller in both columns). Heap start (end of `.dram0.bss`), before to after: CardPuter 0x3fca1810 to 0x3fca16b0 and T-Embed 0x3fca52a0 to 0x3fca5140, **352 B lower on each**. Against the stub the CardPuter image grows by 2401 B (2096 B plus the 305 B the stub still carried in `pm.c`, taken as 227 B now): that is the feature's remaining cost, and the 2964 B the orchestrator measured on the board is 352 B less after this change, about 2612 B.

1. **What was taken back, and why it is safe.**
   - `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=n` (`sdkconfig.defaults`). It only selects the light-sleep CPU retention (`sleep_cpu.c`, the DMA link in `rtc_cntl_hal.c`) and is read by `esp_sleep_start_safe` only in its light-sleep branch and by `esp_light_sleep_start`. Nothing in the tree starts a light sleep (`esp_light_sleep_start`, `esp_pm_configure`, tickless idle and `PM_ENABLE` are all absent; `test_light_sleep_cpu_retention_stays_out_of_the_image_while_nothing_light_sleeps` pins that premise from the index). The deep-sleep path (`esp_deep_sleep_start` -> `deep_sleep_start` -> `esp_sleep_start` -> `esp_sleep_start_safe(deep_sleep=true)` -> `rtc_sleep_start`) never reaches the retention code: deep sleep powers the CPU domain down by itself and wakes through the ROM reset, so nothing is restored. No code moved to flash, so no cache-off path gained a flash call.
   - `pm_lock_t`: byte-wide `mask` and counts (a mask is two bits, a count never passes 12; a `_Static_assert` keeps both). 305 B to 227 B. The 12-holder bound and `PM_HOLDER_NAME_MAX` are unchanged, so the ioctl ABI is untouched.
2. **What was examined and not taken.**
   - `CONFIG_RTC_CLK_FUNC_IN_IRAM=n` (2692 B) and `CONFIG_RTC_TIME_FUNC_IN_IRAM=n` (1185 B): not safe. `rtc_clk_cpu_set_to_default_config` is called by `system_internal.c` (`esp_restart_noos`, which runs with the cache off) and `rtc_clk_slow_freq_get_hz` by `panic.c`; both are in the link map's cross-reference table. These bytes are also in `main`, so they are not part of the drop.
   - `CONFIG_ESP_REGI2C_CTRL_FUNC_IN_IRAM=n`: `rtc_sleep` (cache-off path) calls those functions.
   - `CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND=n`: its code is the startup hook in flash, no IRAM gain.
   - `CONFIG_PM_SLP_IRAM_OPT`, `CONFIG_ESP_SLEEP_POWER_DOWN_FLASH`, `CONFIG_PM_RTOS_IDLE_OPT`: already off.
   - `CONFIG_ESP_IPC_ISR_ENABLE`: no prompt; it is on for any dual-core build, and `deep_sleep_start` stalls the second core with it so that core cannot write RTC memory while its CRC is computed.
3. **Irreducible.** About 2.1 KB of IRAM that ESP-IDF's source forces there (`FORCE_IRAM_ATTR` or `IRAM_ATTR` on functions that run with the cache suspended or the flash about to lose power: `esp_deep_sleep_start`, `esp_sleep_start_safe`, `esp_sleep_isolate_digital_gpio`, `rtc_sleep_start`, the IPC stall, the clock sync around it), about 110 B of their statics, and the 227 B ledger. A linker fragment can add a mapping but not override `IRAM_ATTR`, and `third_party` and ESP-IDF stay untouched, so 512 B is not reachable with the feature in the image. The bound is the owner's to change, or to relax by a board option that leaves the sleep path out of the link (not in this spec's scope; the HAL links the same code with or without a wake pin by design).
4. Everything the earlier verification approved is unchanged; the gates are listed in the builder's hand-back.

## Owner decision (2026-12-23) on AC15
The ~2.4 KB of internal RAM that deep sleep costs the CardPuter are accepted, **on one condition: WiFi and the launcher still work together there.** AC15 becomes: on the CardPuter, with the launcher running and `wifi_daemon` connected, every app of the release profile that starts on main still starts on this branch, the icon cache stage included, and internal free and largest block are recorded next to main's. The orchestrator runs it before any merge; a failure reopens the question (a board option that leaves sleep out, or RAM-05 merged first).

## Merge onto train 2 (2026-12-24)

- **ABI 22**, `DuneOS 0.22.0`: train 2 is at 21, so the new permission bit takes the next number. The figures 18 above are this branch's before the merge.
- **`power` is a member of the `cli-core` group** and declares the capability `wake_pin` (`board.yaml` `power.wake_pin`), as train 2 asks of a command only some boards can run: it is in every CardPuter and T-Embed image that names the group, and skipped with one printed line elsewhere. No profile names it by hand.
- **Name** (ADR 083 §4): `power` has no Linux counterpart that keeps its contract. Compared with `systemctl suspend`, `rtcwake` and `systemd-inhibit`; the reason is in ADR 083's table. A usage error goes to fd 2 and exits 1, and lines end with a bare newline, like every other command.
- **Side key of the T-Embed.** INPUT-ISR-01 reads it on an edge interrupt, which `duneos_hal_gpio_set_dir()` clears. The pin wait configured the wake pin at every request, so a refused sleep would have left the key dead until the screen went off and on. The pin is now configured once, in `duneos_pm_init()`, and only read afterwards. On the second train the HAL leaves the pad alone until the sleep starts (ESP-IDF 6.1.1 routes it to the RTC mux inside `esp_deep_sleep_start()`, the HAL file is written on `hal/rtc_io_ll.h`, ADR 085) and masks the pin's interrupt just before, so the move is not read as a press and a refusal needs nothing given back.
- **AC15's script** is `tests/board/pwr-03-ram.yaml`. "On main" in the owner's decision reads "on train 2 without this change", and `wifi_daemon` is `wpa_supplicant`.
- **Static RAM against train 2** (`_heap_start`, `duneos.elf` of both trees): CardPuter 0x3fca0a20 to 0x3fca1390, +2416 B; T-Embed 0x3fca4500 to 0x3fca4e60, +2400 B; M5Stack Core +232 B; Guition +240 B. The RAM section above says every Xtensa board pays the sleep code; the link says otherwise: a board with no wake pin pays the ledger only (`_iram_end` of the Core is unchanged).
- **Flash.** `power` takes 2 sysbin blocks (6976 B) and no other app changes its count: `cardputer-release` 25 free and `cardputer-full` 22, against the margin of 26, so `dbt system size` refuses both (train 2 has 27 and 24). Nothing was taken out to pass; the choice is the owner's.
- **Executable pool, the point to watch in AC15.** The Sleep panel makes Settings' code 28261 B (27765 B before). In the launcher's place beside WiFi it stands with `usb_shell` 23605, `kb_iomatrix` 2619, `syslogd` 2523 and `wpa_supplicant` 7886: 64894 B of the 65536 B pool, 642 B left (1138 B before), before fragmentation. `dbt system size` has no stage for it.
