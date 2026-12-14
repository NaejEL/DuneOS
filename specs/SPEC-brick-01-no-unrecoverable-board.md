Status: PROPOSED
Blocking questions: none
Files scope: sdkconfig.defaults, tools/duneos-bspgen.py, tools/dbt/system.py, tools/dbt/flashimg.py, tools/dbt/capabilities.py, tools/dbt/cli.py, tools/dbt/release.py, tools/dbt/sdkconfig_check.py, tools/dbt/tests/**, profiles/**, apps/user/test_hang/**, main/main.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/init.c, tests/host/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: none
Priority: 1

# SPEC — BRICK-01: no board ends up unrecoverable without opening it

## Context

On hardware on 2026-12-14, a T-Embed CC1101 in USB OTG mode (TinyUSB MSC on `/sd` + CDC, USB-03, since reverted by PR #151) froze during a bulk MSC write from the PC:
- At 16:45:45 it stopped answering SCSI. The host reset it about every 32 s, and it dropped off the bus at 16:47:12.
- It never rebooted by itself. It runs on a battery, so unplugging does nothing, and its reset button is under the battery. Recovering it meant taking the board apart.

It stayed down for three reasons.

**The task watchdog only logs.**
- `sdkconfig.defaults:20-21` sets `CONFIG_ESP_TASK_WDT_EN=y` and `CONFIG_ESP_TASK_WDT_TIMEOUT_S=5`, but nothing sets `CONFIG_ESP_TASK_WDT_PANIC`, so a timeout is only logged.
- Under ESP-IDF defaults the watchdog watches only the idle tasks of CPU0 and CPU1. It catches a task that **spins** and starves an idle task. It does not catch a task that is **blocked** forever while the idle tasks still run.
- The interrupt watchdog is left at the ESP-IDF default, which is enabled. Only `boards/kincony-A16/board.yaml:54` sets its timeout.
- The panic action is the ESP-IDF default, print-and-reboot (`CONFIG_ESP_SYSTEM_PANIC`), but no file states it explicitly.

**There is no software path to download mode.**
- In OTG mode, the only software way into ROM download mode is the shell command `reboot download`. `apps/system/bin/reboot` calls `duneos_reboot_download()` (`kernel/duneos_kernel/src/drivers/usb/drv_usb.c:315`).
- `profiles/t-embed-release/profile.yaml` staged the shell but did not start it in `init_flash`, and the launcher hides apps that have no display.
- `reboot` is a `/bin` app, not a shell builtin. `profiles/cardputer-recovery/profile.yaml` stages only `usb_shell`, so without an SD card `reboot download` cannot run there.
- USB-Serial-JTAG boards do not have this problem: esptool resets them into download mode in hardware.

**No check catches it.**
- `dbt system check` (`tools/dbt/system.py:198`, `check_profile`) refuses nothing of this kind.
- `system build` and `system flash` (`tools/dbt/cli.py:368-420`) never call `check_profile`. Only `system check` (`cli.py:361`) and `dbt release` (`release.py:516`) do.

**How the supervisor recovers apps today:**
- Every app task is pinned to core 0 at priority 2 (`supervisor.h:40`, `supervisor.c:1187-1189`).
- A CPU exception in task context kills the app (`supervisor.c:515-538`). In ISR context it falls through to the ESP-IDF panic (`:540-560`).
- The per-app software watchdog is the `wdt_timer_cb` timer, which runs every 500 ms (`supervisor.c:685`). It kills a spinning app only when the manifest sets `wdt_timeout_ms`. The only tracked app that sets it is `apps/user/test_hardening/duneos.yaml`, at 3000 ms.
- An app that spins without `wdt_timeout_ms` starves IDLE0 forever. Today that only logs. With this spec, it reboots the board.

**Board facts** (`boards/*/board.yaml`, `capabilities.py:114-138`):
- An OTG + CDC board has `usb.mode` set to `otg` (or the legacy `device`) and `usb.cdc.enabled` set. Today that is only the CardPuter.
- The T-Embed uses `console: usb_jtag`.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

1. **Watchdog policy** in `sdkconfig.defaults`, project-wide as in ADR 040.
   - Set `CONFIG_ESP_TASK_WDT_PANIC=y`.
   - Make print-and-reboot the explicit panic action (`CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y`).
   - Make the interrupt watchdog explicit (`CONFIG_ESP_INT_WDT=y`).
   - Keep the idle-task checks on both CPUs.
   - Give each line a one-line comment saying WHY.
   - No board may override this policy through the raw `kconfig:` passthrough. bspgen refuses such an entry, or the test below fails.
2. **Interaction with app recovery, confirmed and documented.** The builder reads ESP-IDF v6.0.1's task-watchdog abort path. In `docs/dev/kernel-internals.md` ("Software WDT and crash recovery") it records whether that abort reaches `app_exception_handler`, and from task or from ISR context. Required behaviour:
   - An app CPU fault in task context is still killed with no reboot.
   - An app that spins with `wdt_timeout_ms` below the task-watchdog timeout is still killed by the supervisor first.
   - Any other starvation of an idle task beyond the timeout reboots the board.
   - The nested-exception `while (1) { }` (`supervisor.c:546-551`) ends in an interrupt-watchdog reset rather than a halt. The builder confirms this from the config and states it in the same doc.
3. **Reset reason at boot.** When the previous reset was a task-watchdog, interrupt-watchdog or panic reset, boot writes one `klog_w` line that names it.
4. **Recovery rule in dbt.**
   - A profile whose board is OTG + CDC fails unless `init_flash` contains `/bin/usb_shell.dap` with `restart: always`, and `apps_flash` contains `reboot`.
   - The error is one line. It names the profile and the board, says there is no software path to ROM download mode, and gives the fix.
   - USB-Serial-JTAG boards, UART-console boards and boards without USB pass.
   - A TinyUSB board with no CDC is refused (Q5).
   - The rule is one function. `check_profile`, `system build` and `system flash` all call it before building or flashing anything.
5. **Profiles.** Fix every tracked profile the rule fails. The expected case is that `cardputer-recovery` gains `reboot`. The builder confirms the full list by running the check.
6. **`apps/user/test_hang`.** A test app that spins forever without yielding, with no `wdt_timeout_ms` and no `heap_size`. It is listed in no release profile and is built by `buildall`. Its header comment says it reboots the board by design.
7. **Docs.**
   - `docs/user/flashing.md` gets a short "If the board seems frozen" section, in this order:
     1. wait for the automatic reboot (about 5-10 s);
     2. use `reboot download` from the shell;
     3. use the per-board button fallback: CardPuter G0 at reset, T-Embed knob at reset.

     It also says that holding BOOT while the watchdog reboots the board enters download mode without the reset button.
   - `docs/dev/kernel-internals.md` covers item 2. The `dbt system check` page under `docs/dev/dbt/` documents the rule.
   - `ROADMAP.md` gets an entry under "Milestone — Finished Xtensa product", a §6 row, and the known gap from Q1.
   - Add a `CHANGELOG.md` `[Unreleased]` entry and one short Hard-Won Lesson in `CLAUDE.md`.

## Acceptance criteria

1. `sdkconfig.defaults` carries `CONFIG_ESP_TASK_WDT_PANIC=y`, `CONFIG_ESP_SYSTEM_PANIC_PRINT_REBOOT=y` and `CONFIG_ESP_INT_WDT=y`. A pytest (`tools/dbt/tests/test_watchdog_policy.py`) asserts them from the tracked file.
2. The same test checks every tracked `board.yaml`, regenerated into `tmp_path` with the `regenerated_root` fixture, without reading any gitignored path.
   - The declared config is `sdkconfig.defaults` plus the regenerated `sdkconfig.board`, merged as `sdkconfig_check.declared_config` does.
   - It keeps `TASK_WDT_EN`, `TASK_WDT_PANIC` and the print-and-reboot choice.
   - It contains no `PANIC_PRINT_HALT` and no `PANIC_GDBSTUB*`, and disables neither idle-task check.
   - A constructed board dict whose `kconfig:` passthrough sets `CONFIG_ESP_TASK_WDT_PANIC=n` is refused by bspgen or reported by the test predicate. This negative case is exercised.
3. A pytest asserts that every tracked app manifest with `wdt_timeout_ms > 0` has it strictly below `CONFIG_ESP_TASK_WDT_TIMEOUT_S × 1000`, read from `sdkconfig.defaults`.
4. Pytests on profiles built in `tmp_path`, for an OTG + CDC board:
   - (a) no `usb_shell` entry in `init_flash` makes `check_profile` return 1, and the output contains the profile name, `usb_shell`, `init_flash` and `reboot download`;
   - (b) `usb_shell` with `restart: no` returns 1;
   - (c) `reboot` missing from `apps_flash` returns 1;
   - (d) a `console: usb_jtag` board with an empty `init_flash` raises no error from this rule;
   - (e) a board with `usb.mode: otg` and no CDC returns 1.
5. A pytest enters `cmd_system_build` and `cmd_system_flash` through `dbt.cli` with `PYTHONPATH=tools`, never through `tools/dbt.py`.
   - Both refuse the profile from 4(a) with a non-zero exit.
   - They refuse before calling `build_profile` or `cmd_flashimg`, which are monkeypatched to fail the test if reached.
6. `test_system_check_passes_for_every_profile` (`tools/dbt/tests/test_assets_sd.py:441`) passes for every tracked profile.
7. `apps/user/test_hang/duneos.yaml` exists without `wdt_timeout_ms`, `buildall` builds it, and no `profiles/*-release/profile.yaml` lists it.
8. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the CardPuter and the T-Embed. The PR states that `build/config/sdkconfig.h` then defines `CONFIG_ESP_TASK_WDT_PANIC 1`.
9. `python3 tools/dbt.py test` and `make -C tests/host test` are green.
10. The docs, ROADMAP, CHANGELOG and CLAUDE.md edits of Scope 7 are present.

## Board run (post-merge, CardPuter only — no T-Embed hardware)

- [ ] MANUAL — `run test_hang` from `usb_shell`. Within 10 s the CDC port drops, the board reboots by itself, `usb_shell` answers again, and `klog` shows the reset-reason line naming the task watchdog.
- [ ] MANUAL — App recovery is unchanged:
  - `run test_crash` returns to the prompt with no reboot;
  - `test_hardening` step 4 is killed with code 125, with no reboot.
- [ ] MANUAL — No spurious reboot:
  - two minutes idle in the launcher;
  - app launches from flash and from SD;
  - a 1 MB `cp` on `/sd`;
  - an MSC copy of 20 MB from the PC.

## Out of scope

- Detecting a task that is **blocked** forever while the idle tasks run (Q1). Bounding the MSC waits is USB-04's job.
- Any T-Embed board change or hardware run.
- The ABI.
- bspgen-generated files.

## Risks

- A path that keeps core 0 busy for more than 5 s without blocking now reboots the board. LEG-37 applies, and the board run covers the common paths.
- If ESP-IDF's abort lands in DuneOS's task-context handler, a spinning app might be killed instead of the board rebooting. Scope 2 settles this. Either outcome is acceptable if it is documented and it does not hang.
- A stale build directory may keep the old value. `tools/dbt/sdkconfig_check.py` should flag it, and AC8 confirms it.

## Open questions

- Q1 — A deadlocked kernel task is invisible to an idle-only task watchdog.
  Default: (a) record it as a known gap with one ROADMAP line. USB-04 removes the known unbounded wait on the MSC path. A kernel liveness heartbeat needs its own spec.
- Q2 — An app that spins past 5 s with no `wdt_timeout_ms` now reboots the board.
  Default: accept it. Apps that need long busy loops declare `wdt_timeout_ms`.
- Q3 — The task-watchdog timeout.
  Default: keep 5 s.
- Q4 — How strict the rule is.
  Default: require both `restart: always` and `reboot` in `/bin`.
- Q5 — A TinyUSB board with no CDC.
  Default: refuse it. No tracked board is affected.
- Q6 — Whether other shells (`telnet_shell`) count as a software path.
  Default: no. They depend on WiFi.
- Q7 — `dbt system flash --no-init` on an OTG board.
  Default: warn, do not refuse.
- Q8 — A new ADR.
  Default: none. The docs pages and the CLAUDE.md lesson record the decision.
- Q9 — The reset-reason boot line was not in the original request.
  Default: keep it. The board run needs it.

Delivered when: merged on green CI; the CardPuter board run is listed in ROADMAP §6 (the row becomes `[x]` only when it is recorded).
