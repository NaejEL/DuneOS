Status: DELIVERED
Blocking questions: none
Files scope: apps/system/bin/stop/**, apps/system/bin/start/**, apps/system/bin/services/services.c, kernel/duneos_kernel/src/supervisor*.c, kernel/duneos_kernel/include/duneos/supervisor*.h, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/CMakeLists.txt, profiles/*/profile.yaml, tests/host/test_svc_*.c, tests/host/Makefile, tools/dbt/tests/test_profile_service_cmds.py, CLAUDE.md, specs/SPEC-svc-01-stop-start.md, README.md, ROADMAP.md, docs/**, tests/host/.gitignore, specs/SPEC-svc-01-stop-start.md, .github/workflows/ci.yml, kernel/duneos_kernel/include/duneos/libdune.h
Depends on: SPEC-perm-01-fs-write-enforcement
Priority: 2

# SPEC — SVC-01: `stop` / `start` shell commands for supervised services
## Goal
Add a `stop <name>` bin command that stops a running supervised service without rebooting. A `restart: always` or `on-failure` service that has been stopped must not be relaunched by the supervisor. Add `start <name>`, which relaunches a stopped service with the path and restart policy it had before. "Stopped" does not survive a reboot. This makes INPUT-02 AC17 runnable ("Rescan … after `wifi_daemon` is stopped", `specs/SPEC-input-02-wifi-intents.md:165-167`).

## Context
All paths below are in the worktree `/home/naej/repos/DuneOS.harness-wt/st7789-01-warnings`. The rgkb index was not consulted for this worktree. No rgkb note applies.
- **How `restart` works today** (`apps/system/bin/restart/restart.c:6,29`): it declares `extern int duneos_supervisor_restart_by_name(const char *)` itself. Its manifest says `required_abi_version: 1` and `permissions: 0` (`restart/duneos.yaml`), so the symbol resolves through the legacy per-symbol table: `symbols.c:314` `SYM(...)`, which has `required_perm` 0 (`symbols.c:63`). It also appears in the ABI-3 typed table (`api.h:167`, `api.c:288`, `libdune_sys.c:89`). All 28 bins under `apps/system/bin/` declare ABI 1.
- **Kernel side** (`supervisor.c:1174-1193`): `slot_by_name` (`:318-323`, active slots only) finds the slot. The function sets `slot->force_restart` and posts `exit_msg_t{task, 0, forced=true}` on `s_exit_queue`. It returns `-1` on failure, which breaks ADR 001.
- **The supervisor exit loop** (`supervisor.c:590-780`) works like this:
  - `should_restart = force_restart || ALWAYS || (ON_FAILURE && code != 0)` (`:604-606`).
  - The circuit breaker counts every restart (`:615-640`).
  - `vTaskDelete`, then fd reclaim, `unload`, and freeing the stack and heap.
  - Relaunch through `duneos_supervisor_launch_policy(rpath, policy)` (`:733`).
  - ADR 031 chain handoff (`:742-768`).
  - Finally the `init.c` exit observer, which releases pending `after:` dependents (`init.c:317-350`).
- **Slot state** (`supervisor.c:191-249`) holds `restart_policy`, `restart_path`, `restart_count` and `force_restart`. An inactive slot is reused by `slot_alloc` (`:329-332`), so nothing currently remembers a stopped service.
- **`services`** (`apps/system/bin/services/services.c:38-52`) lists active slots only. `list_slots` returns active slots only (`supervisor.c:1114-1128`). Two other callers rely on that: `apps/user/wifi/wifi.c:114` and `apps/user/settings/settings.c:450`.
- **Captured bins run in the shell's task** (CLAUDE.md, ADR 016). `stop usb_shell` typed in `usb_shell` would therefore delete the caller's own task and leave nothing to relaunch it.
- **ADR 044** (`docs/adr/044-daemon-control-plane.md`) covers daemon *verbs* over the mailbox. Lifecycle control is not covered, and a stop has to work on a wedged daemon that no longer reads its mailbox. Stop is therefore a supervisor action, the same way `restart` is.
- **Profiles that ship `restart`**: cardputer-contest, cardputer-default, cardputer-net, kincony-a16-default, t-embed-default.
- **t-embed-gfx** ships `services` and `wifi_daemon` but not `restart`, and it is the T-Embed WiFi profile AC17 needs (see Q1).
- **Host tests**: `tests/host/Makefile` `TESTS :=`, `tassert.h`.
- **PERM-01** (`factory/perm-01-fs-write-enforcement`) is changing the fs entries in `api.c` and `supervisor.c`.

## Acceptance criteria
- [ ] AC1 — A kernel function `int duneos_supervisor_stop_by_name(const char *name)` is declared in `kernel/duneos_kernel/include/duneos/supervisor.h`. Return values:
  - `0` when the stop was queued;
  - `-EINVAL` for NULL or empty `name`;
  - `-ENOENT` when no active slot has that name;
  - `-EBUSY` when the target slot is the caller's own slot, such as a shell running `stop` captured.

  Check: `grep -n stop_by_name kernel/duneos_kernel/include/duneos/supervisor.h` returns one match.
- [ ] AC2 — The function is exported through the legacy symbol table only. `symbols.c` has `SYM("duneos_supervisor_stop_by_name", …)` next to `:314`. `api.h`, `api.c`, `libdune_sys.c` and `DUNEOS_ABI_VERSION` (`abi.h:23`, still `3`) are unchanged. Check: `git diff main -- kernel/duneos_kernel/include/duneos/api.h kernel/duneos_kernel/src/api.c kernel/duneos_kernel/include/duneos/abi.h libdune/` is empty.
- [ ] AC3 — When a service is stopped, the supervisor:
  - tears it down along the existing forced-exit path (task deleted, fds reclaimed, app unloaded, stack and heap freed);
  - does not relaunch it, whatever its policy (`always`, `on-failure`, `no`);
  - does not increment `restart_count` or the circuit-breaker window.

  Klog prints `'<name>' stopped` and never `— restarting` for that exit.
- [ ] AC4 — The decision "restart after this exit?" is a pure function with no FreeRTOS or ESP-IDF dependency, used by the supervisor loop. The host test `tests/host/test_svc_policy.c` is listed in `TESTS` in `tests/host/Makefile`. It covers the inputs {policy no / always / on-failure} × {exit code 0, non-0} × {stopped, force_restart, neither} × {chain handoff set}, and asserts that:
  - a stop always wins;
  - `force_restart` overrides the policy;
  - without a stop, behaviour is identical to `supervisor.c:604-610` today.

  Check: `make -C tests/host test_svc_policy && tests/host/test_svc_policy` exits 0.
- [ ] AC5 — `start <name>` relaunches a service stopped since boot. It uses the `restart_path` and `restart_policy` the service had when stopped, and clears its stopped mark. Return values are 0 or -errno: `-ENOENT` when the name is unknown or was never stopped, `-EALREADY` when the service is already active. A later `stop` and a new app launch cannot overwrite the stopped record of another service. The kernel function is exported the same way as in AC2.
- [ ] AC6 — `apps/system/bin/stop/` and `apps/system/bin/start/` exist, with `duneos.yaml` (`required_abi_version: 1`, `permissions: 0`, same shape as `restart`) and a `.c` file. Output:
  - with no argument: `usage: stop <name>` / `usage: start <name>`;
  - on success: `stop: '<name>' stopped` and `start: '<name>' started`;
  - on failure, a distinct message per errno from AC1/AC5, for example `stop: '<name>' not found` and `stop: '<name>' is this shell`.

  Check: `python tools/dbt.py buildall` builds both with no new warning. `python tools/dbt.py info` on each shows the matching kernel symbol as undefined.
- [ ] AC7 — `services` also lists stopped services, with STATE `stopped` next to the existing `active` rows. The `duneos_slot_info_t` contract used by `wifi.c:114` and `settings.c:450` is unchanged: an entry with `active == false` is never reported as running.
- [ ] AC8 — Every profile that lists `restart` in `apps_flash`, plus t-embed-gfx (Q1), also lists `stop` and `start`. The pytest test `tools/dbt/tests/test_profile_service_cmds.py` reads the tracked `profiles/*/profile.yaml` (from the git index, no gitignored path) and fails if a profile ships `restart` or `services` without `stop` and `start`. Check: `python -m pytest tools/dbt/tests -q` passes.
- [ ] AC9 — `idf.py build` (or `dbt flash kernel --build-only`) passes for the CardPuter with no new warning. `python tools/dbt.py system build` passes for each profile touched in AC8.
- [ ] AC10 — Post-merge hardware check on a CardPuter with cardputer-default:
  1. `stop wifi_daemon` prints the success line. `services` shows `wifi_daemon` as `stopped` immediately and still after 10 s. `klog` has no relaunch line for it.
  2. `start wifi_daemon` brings it back as `active`, policy `always`.
  3. `stop nosuch` prints the not-found message.
  4. `stop usb_shell` typed in `usb_shell` is refused and the shell keeps running.
  5. After `stop wifi_daemon`, `reboot` comes back with `wifi_daemon` active.

  No watchdog, stack-watchpoint or reboot report throughout.
- [ ] AC11 — `CLAUDE.md:93` "bin/ (28 commands)" is updated to the new count, and every other place that states the count is updated in the same edit. Check: `grep -rn "28 commands" CLAUDE.md docs ROADMAP.md` returns nothing.

## Out of scope
- `api.h` / `api.c` / `libdune` and an ABI bump. This also avoids overlapping with PERM-01.
- Making `restart_by_name` return -errno: that is existing ADR 001 debt; note it, do not fix it here.
- New ADR 044 mailbox verbs.
- Bspgen-generated files and `boards/*/init.yaml`.
- Persisting "stopped" across reboots.
- Stopping captured, non-slot apps.

## Risks
- **Self-stop and the only console.** Stopping your own shell would leave you locked out until reboot. AC1's `-EBUSY` only protects the caller's own slot. Stopping a *different* sole shell (for example `jtag_shell` from `telnet_shell`) is still allowed (Q3).
- **`after:` dependents.** A stop is an exit, so `init.c`'s observer releases pending `after:` dependents of the stopped service. That is the right behaviour for `restart: no` predecessors, and surprising for an `always` predecessor that was meant never to exit (Q4).
- **Chain handoff.** Stopping a chain-watched child relaunches its ADR 031 parent (`:762-768`). Stopping a parent while `chain_child` is set launches the child. Both paths must stay coherent.
- **Merge conflicts with PERM-01** in `supervisor.c`. Keep the edits localized to the exit-loop decision and new functions.
- **Memory.** A stopped record must cost only the slot struct, not a stack or heap; no PSRAM on the CardPuter. Two more `.dap` files take sysbin space on six profiles, which `dbt system size` should confirm.
- **Layout mismatch in `services.c`.** `services.c:15-20` mirrors `duneos_slot_info_t` with `int active` where the kernel uses `bool` (`supervisor.h:159-164`). The offsets happen to match. AC7 must not make it worse.
- **LEG-37.** This changes what a physical board runs (exit loop), so the on-board AC10 is required — after merge, since the PO waived pre-merge board runs on 2026-12-10.

## Open questions
- Q1 — Should t-embed-gfx (wifi_daemon + `services`, no `restart`) get `stop`/`start`? AC17 runs on the T-Embed WiFi profile. Options: (a) profiles shipping `restart` only, as literally asked; (b) also every profile shipping `services`; (c) also add `restart` to t-embed-gfx.
  Default: (b). It covers the board the motivating check runs on and keeps "the profile has a service listing, so it has service control" consistent.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should `start` ship now, or only `stop`?
  Default: ship both. The slot already holds `restart_path` and `restart_policy`, and without `start` the only way back is a reboot.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should the kernel refuse to stop the last running shell or console service, not just the caller's own slot?
  Default: no. Only `-EBUSY` on the caller's own slot. Recovery is a reboot, and "stopped" does not persist.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should stopping a service release its `after:` dependents in `init.c`?
  Default: yes, a stop is treated like any other exit. No change to `init.c`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should "stopped" persist across reboots?
  Default: no, as the need says. It is RAM-only state.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — Should `restart <name>` work on a stopped service?
  Default: no. `restart` keeps acting on active slots only and reports not-found; use `start`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
