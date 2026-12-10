Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/supervisor_policy.c, kernel/duneos_kernel/src/captured_state.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/supervisor_policy.h, kernel/duneos_kernel/include/duneos/captured_state.h, kernel/duneos_loader/src/loader.c, kernel/duneos_loader/include/duneos/loader.h, apps/system/bin/restart/restart.c, tests/host/test_svc_policy.c, tests/host/test_captured_state.c, tests/host/Makefile, docs/adr/016-captured-app-exit.md, ROADMAP.md, specs/SPEC-sup-02-supervisor-hardening.md, tests/host/.gitignore, specs/SPEC-sup-02-supervisor-hardening.md, CLAUDE.md, docs/adr/037-shell-scripting.md
Depends on: none
Priority: 2

# SPEC — SUP-02: supervisor hardening follow-ups (restart refusal and -errno, stale exit messages, buffered-runner stack guard, captured runs from non-slot tasks)
## Goal
Close the four follow-ups that SVC-01 and EXIT-01 recorded in `ROADMAP.md:1396-1414`:
1. `restart_by_name` must refuse a slot that is still loading and must return -errno.
2. A stale exit message must not kill an instance relaunched into the same slot.
3. The buffered captured runner needs the LEG-37 stack guard.
4. A captured run held by a non-slot task must not be held forever.

Exported signatures stay unchanged.

## Context
(Paths are relative to the up-to-date tree, origin/main after PERM-01, EXIT-01 and SVC-01.)
- **`duneos_supervisor_restart_by_name`** (`kernel/duneos_kernel/src/supervisor.c:1370-1389`):
  - It returns `-1` for a NULL name and for "not found".
  - It sets `slot->force_restart` before checking anything.
  - It posts `{ .task = slot->task, .forced = true }` even when `slot->task` is NULL. A slot is NULL while loading, because `app_task_entry` assigns it at `:379`. `supervisor_task` then calls `vTaskDelete(NULL)` at `:669`, which deletes itself.
  - `stop_by_name` (`:1391-1418`) already refuses this case with `-EAGAIN`, refuses the caller's own slot with `-EBUSY`, and uses `-EINVAL`/`-ENOENT`.
  - The header comment (`include/duneos/supervisor.h:242-244`) documents `-1`.
  - The symbol is exported through `symbols.c:320`, `api.c:321`, `api.h:167`, `libdune.h:140` and `libdune_sys.c:89`.
  - The only in-tree caller is `apps/system/bin/restart/restart.c:29`, which tests `!= 0` and prints "not found" for every failure. `apps/system/bin/stop/stop.c` is the model that maps each errno to its own message.
- **Stale exit messages:**
  - `exit_msg_t` (`supervisor.c:263-267`) carries only `task`, `code` and `forced`.
  - The task handle is `&slot->tcb` (`:1012`), so a relaunch into the same slot reuses it. `slot_alloc` (`:346-357`) reuses inactive slots first.
  - `supervisor_task` resolves a message with `slot_by_task(msg.task)` (`:593`). The relaunch happens in the same loop (`:756`).
  - Five producers post to `s_exit_queue`: `duneos_supervisor_app_exited` (`:1230-1238`), `vApplicationStackOverflowHook` (ISR, `:514-525`), `wdt_timer_cb` (`:570-580`), `restart_by_name` (`:1386`) and `stop_by_name` (`:1415`).
  - `captured_reap(msg.task)` (`:670`) runs on every processed message. Its comment at `:1097-1099` already relies on the handle being reused.
- **Buffered runner:**
  - `duneos_loader_run_captured` (`kernel/duneos_loader/src/loader.c:1870-1950`) has no stack check.
  - `duneos_loader_run_captured_streamed` (`:1975-1992`) calls `captured_free_stack()` (`:1958`) after `captured_acquire`. If less than `CAPTURED_MIN_STACK` (4096, `:1973`) is free, it releases the run and returns `ESP_ERR_NO_MEM`.
  - `loader.h:95-116` documents `ESP_ERR_NO_MEM` only for the streamed runner.
  - EXIT-01 left this open as its spec Q4 (`specs/SPEC-exit-01-per-task-captured.md:54,69`).
  - No in-tree app calls the buffered runner: `shell_cmds.c:302` uses the streamed one. The buffered runner is reachable only through the ABI (`api.c:190`, `symbols.c:330`, `libdune_sys.c:127`).
- **Non-slot holders:**
  - The run record is `s_cap` (`supervisor.c:290`) over the pure `kernel/duneos_kernel/src/captured_state.c`.
  - `duneos_captured_acquire` accepts any non-NULL task (`captured_state.c:6-13`).
  - `captured_reap` is called only from `supervisor_task` (`supervisor.c:670`).
  - A pthread does not reach that call when it holds the run and then dies, for example through `pthread_exit` (exported, `api.c:290`) called inside the app body. The run then stays held and every shell gets `ESP_ERR_TIMEOUT` ("busy") from then on.
  - An exception on a non-slot task already panics the kernel (`supervisor.c:459-479`).
  - Today every in-tree captured run comes from a slot task: `usb_shell`, `uart_shell`, `telnet_shell` and `g_shell` through `shell_core`.
  - Threads already carry an owner through `s_owner_key` (PERM-01, `:1111-1127`).
- **Host-test pattern:** `supervisor_policy.c`/`supervisor_policy.h` with `tests/host/test_svc_policy.c`, and `captured_state.c` with `tests/host/test_captured_state.c`. Both are built with `-Werror` by `tests/host/Makefile:116-125`, which keeps them free of ESP-IDF and FreeRTOS. The gate is `make -C tests/host test`.
- `DUNEOS_ABI_VERSION` is 3 (`abi.h:23`). `exit_msg_t` and `app_slot_t` are internal to `supervisor.c` and not part of the ABI.

## Scope
1. `restart_by_name` validates its target before any side effect, returns 0 or -errno (ADR 001), and the `restart` bin reports each case.
2. Each slot has a generation (or an equivalent) that `exit_msg_t` carries. `supervisor_task` ignores any message whose generation is not the slot's current one.
3. The buffered runner gets the same `CAPTURED_MIN_STACK` guard as the streamed runner.
4. Decision for (4), overridable by Q1: a task that is not an active slot's task cannot acquire the captured run, so no non-slot holder can exist.

## Acceptance criteria
- [ ] AC1 — `duneos_supervisor_restart_by_name` returns:
  - `-EINVAL` for a NULL or empty name;
  - `-ENOENT` when no *active* slot has that name, a stopped record included;
  - `-EAGAIN` when the slot is active but its task is still NULL;
  - `0` when the forced exit is queued.

  On every non-zero return, no message is posted and `slot->force_restart` is unchanged. The decision lives in a pure function in `supervisor_policy.c`, and `tests/host/test_svc_policy.c` covers each of the four outcomes. Verified by `make -C tests/host test` and by reading `supervisor.c`: no `xQueueSend` and no `force_restart = true` happens before the refusal checks.
- [ ] AC2 — No `return -1` remains in `restart_by_name`. The `supervisor.h` comment lists the codes from AC1. Compared with the merge base, `git diff` shows no change to `abi.h`, `api.h`, `symbols.c:320`, `api.c:321` or the `libdune.h:140` prototype, and `DUNEOS_ABI_VERSION` stays 3.
- [ ] AC3 — `apps/system/bin/restart/restart.c` prints a separate message for 0, `-ENOENT`, `-EAGAIN` and `-EINVAL`, plus a default branch that shows the code, following `stop.c`. Verified by reading the source and by `python tools/dbt.py buildall` succeeding.
- [ ] AC4 — The slot's generation advances on every launch into that slot: first launch, policy relaunch, `start_by_name` and handoff. `exit_msg_t` carries a generation, and each of the five producers listed in Context fills it from the slot it targets at posting time. The ISR and timer producers must not take `s_lock`. Verified by reading `supervisor.c`: every `exit_msg_t` initialiser sets the field.
- [ ] AC5 — When a message's generation differs from its slot's current one, `supervisor_task`:
  - does not call `vTaskDelete`;
  - does not call `captured_reap`;
  - does not change `s_active_count`, `s_want_restart`, `restart_count` or the breaker counters;
  - does not give `s_exit_event` or `s_all_done`;
  - logs one `klog_d` "stale" line.

  Verified by reading `supervisor.c`.
- [ ] AC6 — The "is this message current" predicate is pure, lives in `supervisor_policy.c`, and is covered by `test_svc_policy.c`: same generation means current, a different one means stale, and the comparison holds across `UINT32_MAX` → 0. Verified by `make -C tests/host test`.
- [ ] AC7 — The stack check in `duneos_loader_run_captured` runs after `captured_acquire` and before `close(STDOUT_FILENO)`. When less than `CAPTURED_MIN_STACK` bytes are free, it releases the run, leaves fd 1 untouched and returns `ESP_ERR_NO_MEM`. The `loader.h` comment on the buffered runner lists `ESP_ERR_NO_MEM`. Verified by reading `loader.c` and `loader.h`.
- [ ] AC8 — Acquiring the run from a task that is not an active slot's task is refused and leaves `s_cap` unchanged. Both runners return the refusal code from Q2, which is distinct from `ESP_ERR_TIMEOUT` and `ESP_ERR_INVALID_STATE`, and `loader.h` documents it. If the refusal is decided inside `captured_state.c`, `test_captured_state.c` gains a case for a refused non-slot acquire that leaves the state usable by a slot task. Verified by `make -C tests/host test` and by reading the source.
- [ ] AC9 — `docs/adr/016-captured-app-exit.md` gains a dated paragraph in its EXIT-01 addendum saying that only slot tasks may hold the captured run, and why. In `ROADMAP.md`, the follow-up sentences at `:1396-1399` and `:1410-1414` are replaced by a SUP-02 entry that points to this spec.
- [ ] AC10 — The following gates pass:
  - `idf.py build` with no new warning compared with the merge base;
  - `python tools/dbt.py buildall`;
  - `make -C tests/host test`;
  - `python -m pytest tools/dbt/tests -q`.
- [ ] AC11 — LEG-37: the PR description states the frame-size delta for both runners, `duneos_exit` and the loader's `captured_acquire`, measured with `-fstack-usage` or `objdump`. The streamed runner's frame does not grow.
- [ ] AC12 — Post-merge check by the PO, not a merge gate, on the CardPuter:
  - `restart <svc>` on a running service relaunches it;
  - `restart <svc>` issued right after `start <svc>` prints "still starting" or restarts it, and never reboots or hangs;
  - `run test_crash` from `usb_shell` returns to the prompt.

## Out of scope
- Any ABI struct or exported-signature change, and any `DUNEOS_ABI_VERSION` bump.
- `stop_by_name` and `start_by_name` semantics, beyond filling the generation and optionally sharing AC1's pure decision.
- Reaping the threads of a killed app, PERM-02, and the Phase 26 `task.h`/`supervisor.h` errno migration of other functions.
- bspgen-generated files and `boards/*`.

## Risks
- **Generation read from ISR or timer context.** It must be a plain word read that cannot tear. If a producer can see the generation of the slot's *next* instance, a stale message would look current. Bumping the generation before the new task exists closes this; the Builder must state the ordering.
- **Dropping a legitimate exit.** If any launch path forgets the bump, or a producer forgets the field, a real exit is ignored: the count stays inflated and `wait_for_completion` hangs (Hard-Won Lesson on fast-exiting apps). AC4 and AC5 cover this by inspection only, so the board check in AC12 matters.
- **Behaviour change for out-of-tree callers.** Apps that compared `restart_by_name(...) == -1` will now see other negative values. An app thread calling either runner is now refused. Neither changes the ABI layout. No in-tree caller is affected.
- **Memory.** The change adds 4 B per slot and grows each `s_exit_queue` item by 4 B, about 4 × 4 B in total. This is negligible on the CardPuter (no PSRAM).
- **LEG-37.** Both runners run on the shell's stack. The buffered guard adds a call, and the non-slot check adds a slot walk in acquire, so the frame delta must be measured (AC11).

## Open questions
- Q1 — How to handle a non-slot holder of the captured run.
  - (a) Refuse acquisition from non-slot tasks.
  - (b) Allow it, and reap through a thread-exit hook: a pthread key destructor, or FreeRTOS TLS deletion callbacks.
  - (c) Both.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

  Default: (a). It covers every way a non-slot task can die (`pthread_exit`, a deletion by IDF), it can be host-tested, and no in-tree caller needs anything else. Option (b) depends on IDF destructor timing and only covers pthreads.
- Q2 — Which code the runners return for a refused non-slot acquire.
  Default: `ESP_ERR_NOT_ALLOWED`. It can be told apart from "busy" (`ESP_ERR_TIMEOUT`) and "nested" (`ESP_ERR_INVALID_STATE`). If ESP-IDF v6.0.1's `esp_err.h` lacks it, use `ESP_ERR_NOT_SUPPORTED` and document it in `loader.h`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should `restart_by_name` refuse the caller's own slot with `-EBUSY`, as `stop_by_name` does?
  Default: no, keep today's behaviour. A shell restarting itself is a valid request, and `captured_reap` already covers a slot task deleted mid-run.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — `restart` on a slot whose `stop` is already queued: stop wins (`supervisor_policy.h`), the restart returns 0 and has no effect.
  Default: unchanged. With the generation in place the restart message is dropped as stale and cannot touch a later instance.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should `stop_by_name` reuse AC1's pure decision function, with its codes unchanged?
  Default: yes, so the two refusal tables cannot drift apart. `stop.c` output is unchanged.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
