Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/include/duneos/supervisor_policy.h, tests/host/test_svc_policy.c, tests/host/Makefile, README.md, ROADMAP.md, specs/SPEC-sup-03-breaker-clean-exit.md, .github/workflows/ci.yml
Depends on: SPEC-sup-02-supervisor-hardening
Priority: 2

# SPEC — SUP-03: a service that exits cleanly must not trip the restart circuit breaker
## Context

Board finding on 2026-12-11: T-Embed, main 778ad41, profile `t-embed-default` (`profiles/t-embed-default/profile.yaml:36` starts `jtag_shell` with `restart: always`). Typing `exit` four times within about 10 s gives this at the 4th:
`E (12454) duneos/supervisor: 'jtag_shell' exited (code 0) — circuit breaker tripped, restart disabled`.
After that the board has no console until it is power-cycled.

What the code does today (read on main 1b62114):
- `exit` in the shell is `duneos_exit(0)` (`apps/system/shell_core/shell_cmds.c:865`). It takes no argument, so the code is always 0.
- `supervisor.c:686-707` counts every exit whose action is `DUNEOS_EXIT_ACTION_RESTART` against the breaker, whatever the exit code and whatever the reason. The counting is not in the pure policy file: it is inline in `supervisor_task`. Defaults are `DUNEOS_BREAKER_DEFAULT_MAX 3u` and `DUNEOS_BREAKER_DEFAULT_MS 30000u` (`supervisor.c:333-334`). The trip test is `crashes_in_window > max`, so the 4th restart inside 30 s trips. That matches the board log.
- A `restart <name>` posts a forced exit with `code = 0` and sets `slot->force_restart` (`supervisor.c:1554-1555`). So four user restarts in 30 s also trip the breaker.
- Crash-type exits carry codes that are never 0: `DUNEOS_EXIT_CRASHED 127`, `DUNEOS_EXIT_STACK_OVF 126`, `DUNEOS_EXIT_WDT 125` (`supervisor.h:43-45`).
- Breaker state lives only in the internal `app_slot_t` (`supervisor.c:220-228`). It is kept across automatic restarts of the same app and reset when the slot hosts a different app (`supervisor.c:966-997`). It is not part of `duneos_slot_info_t` or of any ABI struct.
- The comment and the docs say the breaker counts "crashes": `supervisor.c:220`, `README.md:172` ("a service that crashes more than 3 times in 30 seconds") and `ROADMAP.md:285`. The code counts every exit that leads to a restart. `README.md:172` also says "Your USB CDC console stays alive". That is false on the T-Embed, which has no `usb:` section and whose console is `jtag_shell` (`profiles/t-embed-default/profile.yaml:8-9`).
- A service can legitimately exit 0 immediately, in a loop. On a board with no `buttons:` section, `btn_gpio` is a stub `app_main(void) { duneos_exit(0); }` (`apps/system/btn_gpio/btn_gpio.c:21-24`). Under `restart: always`, the breaker is the only thing that stops that stub from being reloaded forever, a reload loop that churns load, unload and the heap on a board with no PSRAM.

### Decision: how a clean exit counts (options ranked)

1. **Retained: an exit counts only if it looks like a loop.** It counts when the code is non-zero, or when the instance exited 0 within a minimum uptime of its launch. A clean exit that the user asked for (`exit` typed, or `restart <name>`) never counts. A clean exit after the minimum uptime does not count.
   - Pros: this separates a human (seconds between exits) from a stub that exits on its first instruction (milliseconds). It keeps the existing protection against the `btn_gpio` stub loop. It fits in a pure function, and it needs no per-service configuration and no ABI change.
2. **Code 0 never counts.** This is the simplest option, but it removes the only brake on a service that exits 0 at once (the `btn_gpio` stub case). The result would be an endless reload loop, which is a regression for every board without buttons.
3. **Code 0 counts against a separate, longer window.** This only pushes the bug further out: an enthusiastic user still trips it, just later. It also doubles the breaker state, and the threshold cannot be justified.
4. **The shell is exempt.** The kernel has no concept of "shell" or "console": it would need a manifest flag or a name list. It also does not fix daemons that exit cleanly. And it disables the protection exactly where a crash-looping binary hurts most.

### On the "only console shell" question

Once option 1 is in place, the console shell trips only after at least 4 exits in 30 s that are non-zero or almost instant: a genuine crash loop. Relaunching a binary that crashes on its own is pointless. Recovery for that case is a power cycle, since breaker state is RAM-only, or the recovery pin (`README.md:174`).

One case does not fit that reasoning. A bin run captured by the shell runs on the shell's task, so a crash in it kills the shell with code 127 ("reaping a crashed host", `ROADMAP.md`, EXIT-01). Running `test_crash` four times in 30 s therefore still trips the console. That belongs to the on-device test still open in ADR 016 ("run test_crash must return to the prompt without restarting the shell"), not to this spec. Q2 records it, and the recommendation there is a separate follow-up.

## Scope

- The decision "does this exit count toward the breaker, and does it trip it" moves into a pure function, or functions, declared in `kernel/duneos_kernel/include/duneos/supervisor_policy.h` and defined in `kernel/duneos_kernel/src/supervisor_policy.c` (no ESP-IDF, no FreeRTOS). The inputs are:
  - the exit code
  - whether the restart was requested by the user (`force_restart`)
  - the instance's uptime
  - the window state (start, count)
  - `now`, the threshold and the window length

  The output is "counted / not counted" plus "tripped / not tripped", with the updated window state.
- Rule: an exit counts if and only if `code != 0`, or (`code == 0` and the restart was not requested by the user and uptime is below the minimum). An exit that does not count leaves the window state unchanged: it neither counts nor resets it. The threshold (3), the window (30 s) and the `count > max` comparison do not change.
- `supervisor.c` records each instance's launch time in the internal `app_slot_t`, applies the pure function in place of the inline block at `supervisor.c:686-707`, and keeps the existing log message when the breaker trips.
- `tests/host/test_svc_policy.c` covers the new function. It is built by the existing `test_svc_policy` rule in `tests/host/Makefile` and run in CI by `make -C tests/host test`, already wired in `.github/workflows/ci.yml:22-23`, so no change to ci.yml is expected.
- Every claim about the breaker is corrected in the same change: `supervisor.c:220-223`, `README.md:172` (the counting rule, and the USB CDC console that does not exist on every board) and `ROADMAP.md:285`.
- `ROADMAP.md` gets an entry `- [ ] **SUP-03 — …**` right after the SUP-02 entry, pointing to this spec, with the post-merge T-Embed run as its open item.

## Acceptance criteria

- [ ] AC1 — The breaker decision is a function declared in `kernel/duneos_kernel/include/duneos/supervisor_policy.h` and defined in `kernel/duneos_kernel/src/supervisor_policy.c`. Verified by: `grep -n "#include" kernel/duneos_kernel/src/supervisor_policy.c` lists no `esp_*`, `freertos/*` or `duneos/supervisor.h` header, and `make -C tests/host test_svc_policy` compiles it with the host gcc.
- [ ] AC2 — A user-requested clean exit does not count. Verified by: in `test_svc_policy.c`, from an empty window, N ≥ 10 successive exits with `code == 0` and uptime ≥ the minimum, spaced 2.5 s apart, are never counted, never trip, and leave the counter at 0. This reproduces the board scenario.
- [ ] AC3 — A user restart does not count. Verified by: in `test_svc_policy.c`, exits with `code == 0` and the user-requested flag set do not count and do not trip, including with an uptime of 0 ms.
- [ ] AC4 — A genuine crash loop still trips, with unchanged thresholds. Verified by: in `test_svc_policy.c`, for each code in {1, 125, 126, 127}, four exits inside 30 000 ms trip at the 4th and not before. Four exits whose 4th falls more than 30 000 ms after the first do not trip.
- [ ] AC5 — An almost-instant clean exit still counts (the `btn_gpio` stub case). Verified by: in `test_svc_policy.c`, four exits with `code == 0`, no user flag and an uptime below the minimum, inside 30 s, trip at the 4th.
- [ ] AC6 — A non-counted exit does not reset the window. Verified by: in `test_svc_policy.c`, the sequence crash, crash, clean exit (uptime ≥ minimum), crash, crash inside 30 s trips at the 4th crash.
- [ ] AC7 — The window arithmetic survives the `now` wrap. Verified by: in `test_svc_policy.c`, a window opened at `UINT32_MAX - 1000` with counted exits after the wrap behaves as it would without the wrap (trip at the 4th inside the window).
- [ ] AC8 — The existing SVC-01/SUP-02 cases of `test_svc_policy.c` are kept unchanged and still pass. Verified by: `make -C tests/host test` exits 0, and `git diff` on `test_svc_policy.c` shows only additions.
- [ ] AC9 — `supervisor.c` no longer computes the breaker inline. Verified by: `grep -n "breaker_crashes_in_window++" kernel/duneos_kernel/src/supervisor.c` returns nothing, and the post-exit path calls the function from AC1. The `circuit breaker tripped, restart disabled` message is still present.
- [ ] AC10 — The kernel builds with no new warning. Verified by: a clean `idf.py build` (PowerShell, board `lilygo-t-embed-cc1101` and board `m5stack-cardputer`) produces no warning absent on main. `DUNEOS_ABI_VERSION` is unchanged and `duneos_slot_info_t` is untouched (`git diff` on `abi.h`, `supervisor.h` and `libdune.h` is empty).
- [ ] AC11 — Docs agree with the code. Verified by: `README.md` no longer says the breaker counts every crash without stating the rule (non-zero code or near-instant clean exit; user `exit` and `restart` do not count). It no longer promises a USB CDC console on boards without `usb:`. The comment at `supervisor.c:220-223` and `ROADMAP.md:285` describe the same rule. A `grep -rn "crashes more than 3 times" README.md ROADMAP.md` returns no stale wording.
- [ ] AC12 — `ROADMAP.md` contains a `- [ ] **SUP-03` entry placed right after the SUP-02 entry, linking `specs/SPEC-sup-03-breaker-clean-exit.md` and naming AC13 as open.
- [ ] AC13 — Post-merge (LEG-37, not a merge gate): on the T-Embed with `t-embed-default`, typing `exit` in `jtag_shell` 10 times within 30 s gives back a prompt every time, and `klog` contains no `circuit breaker tripped`. `restart jtag_shell` 5 times in 30 s behaves the same way.

## Out of scope

- Any change to the breaker thresholds (3 / 30 s), per-service configuration in `init.yaml`, or a "half-open" or cooldown state that would relaunch a tripped service.
- Any exemption keyed on a service's name or role (shell, console).
- Captured-bin crashes taking the shell down (ADR 016, EXIT-01): the open on-device test `run test_crash` stays its own item.
- Bspgen-generated files, `abi.h`, `duneos_slot_info_t`, the loader, `init.c`.
- Replacing `xTaskGetTickCount() * portTICK_PERIOD_MS` with `duneos_hal_monotonic_us()`, unless the Builder needs it for the uptime measurement (see Q4).

## Risks

- Regression of the clean-exit loop protection if the minimum uptime is too low: the `btn_gpio` stub would be reloaded forever (heap churn, no PSRAM on the CardPuter). AC5 guards this.
- If the minimum uptime is too high, a slow service that exits 0 on purpose after a few seconds would count again, recreating the bug. Q1 sets the bound.
- LEG-37: `supervisor_task` grows by one call frame and one timestamp. The supervisor's stack must absorb it. Only the board run (AC13) proves it, and `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` names an overflow.
- The supervisor lock: the new launch timestamp must be written and read under `s_lock`, consistent with the comment at `supervisor.c:653-657` (no I/O under the lock).
- After this change, a console shell can still be lost to a crash loop that a captured bin triggered (Q2). The risk is documented, not removed.

## Open questions

- Q1 — The minimum uptime below which a clean exit counts. Options: (a) 1000 ms; (b) 500 ms; (c) configurable via a `#define` beside `DUNEOS_BREAKER_DEFAULT_*`.
  Default: (a) and (c) together: a `DUNEOS_BREAKER_CLEAN_MIN_UPTIME_MS 1000u` constant in `supervisor.c`, passed to the pure function. A human cannot reload the shell and type `exit` in under 1 s, while a stub exits within milliseconds of its launch.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should a tripped console shell ever be relaunched (cooldown / half-open), given that a crashing captured bin kills the shell? Options: (a) no, the documented recovery is a power cycle or the recovery pin; (b) a single relaunch after a fixed cooldown in SUP-03; (c) a separate follow-up (SUP-04) once the ADR 016 on-device test is settled.
  Default: (c). Option 1 already removes the reported case, the captured crash is owned by ADR 016, and adding a half-open state goes beyond the need. The SUP-03 ROADMAP entry mentions the limitation.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Does a user-requested `restart <name>` with a non-zero code count? A forced restart always posts `code = 0` today (`supervisor.c:1555`), so the case does not occur.
  Default: only `code == 0` combined with the user flag is excluded. A non-zero code always counts, which keeps the rule "non-zero counts" without exception.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Which clock to use for the uptime: the current tick (`xTaskGetTickCount()*portTICK_PERIOD_MS`, as the window does) or `duneos_hal_monotonic_us()/1000` (Hard-Won Lesson).
  Default: the same clock as the existing window, so both measurements compare consistently. Wrap-safety comes from uint32 subtraction (AC7). Migrating the clock is out of scope.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should the breaker reset after a long stable run (for example after a clean exit following the minimum uptime)?
  Default: no. A non-counted exit leaves the window alone (AC6), and the window expires on its own after 30 s, which is already the forgetting mechanism.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
