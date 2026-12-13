Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_loader/src/loader.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/src/captured_*.c, kernel/duneos_kernel/include/duneos/captured_*.h, kernel/duneos_kernel/CMakeLists.txt, apps/system/shell_core/shell_cmds.c, tests/host/Makefile, tests/host/test_captured_state.c, docs/adr/016-captured-app-exit.md, specs/SPEC-exit-01-per-task-captured.md, ROADMAP.md, tests/host/.gitignore, specs/SPEC-exit-01-per-task-captured.md, kernel/duneos_loader/include/duneos/loader.h, CLAUDE.md
Depends on: SPEC-perm-01-fs-write-enforcement
Priority: 2

# SPEC — EXIT-01: decide "captured" per task in duneos_exit and pthread_create
## Goal
Decide whether the caller is captured by looking at the calling task, not at a global flag. Then `duneos_exit()` longjmps only on the task that installed the checkpoint, and `pthread_create` is refused only to that task. While doing this, give defined behaviour to a captured run that two shells request at the same time, and to the captured state left behind when the host task crashes.

## Context
- **Global decision.** `duneos_loader_captured_active()` at loader.c:64-71 returns `s_captured_jmp != NULL`, a process-wide value (loader.c:51-57). `duneos_supervisor_captured_active()` at supervisor.c:1025-1028 forwards to it. Two callers depend on it:
  - `duneos_exit` (supervisor.c:1144-1154) longjmps whenever *any* task is captured. A spawned app that exits while a shell runs a bin jumps onto the shell's `jmp_buf`, which lives on another task's stack. That is UB, crash or stack corruption.
  - `api_pthread_create` (api.c:219-231) returns `EPERM` to *every* task while any captured run is active.
- **Concurrent shells exist.**
  - `profiles/cardputer-net/profile.yaml:52-61` starts `usb_shell` and `telnet_shell`, both `restart: always`.
  - `cardputer-default` and `t-embed-default` run `usb_shell` / `jtag_shell` plus `g_shell`.
  - All of them run bins through `shell_core` (`shell_cmds.c:296-306` → `duneos_loader_run_captured_streamed`).
  - `duneos_loader_run_captured` is also exported to apps (symbols.c:328-330, api.c:190).
- **Runs are already serialised.** Both runners `xSemaphoreTake(s_captured_lock, 0)` (loader.c:1907, about :2029), so a single `jmp_buf` is correct while the lock holds. Three problems remain:
  1. **Second caller.** It gets `ESP_ERR_INVALID_STATE` immediately. `shell_cmds.c:300-303` then prints `"not enough stack to run"`, which is false.
  2. **Exit-code race.** `s_captured_code` is read by `duneos_loader_get_captured_exit_code()` (loader.c:89-96, shell_cmds.c:306) *after* the lock is released. Another shell's run can reset it to 0 or overwrite it.
  3. **State leak on crash.** supervisor.c:660-662 deletes the host task and clears `s_captured_task`, but two things are left set. `s_captured_lock` stays held by a deleted task, so every later captured run is refused. `s_captured_jmp` still points into the dead stack, so the global `captured_active()` stays true.
- **Same-task nesting.** A captured bin that calls `duneos_loader_run_captured` is refused today because the try-take fails. ADR 016 forbids nested runs, and that must stay true.
- **Stack.** The captured runner and `duneos_exit` run on the shell's stack. LEG-37 (CLAUDE.md) applies.

## Acceptance criteria
- [ ] **AC1** — The captured decision used by `duneos_exit` and `api_pthread_create` is true only when the calling task is the one currently between `captured_enter` and `captured_leave`. Verified by reading `duneos_exit` (supervisor.c) and `api_pthread_create` (api.c): neither reaches `duneos_loader_captured_active` / `s_captured_jmp` directly. Both go through one per-task predicate built on PERM-01's attribution.
- [ ] **AC2** — The decision logic lives in a pure C unit with no ESP-IDF or FreeRTOS include. Task handles are opaque `void *`. The unit covers acquire, enter, leave, reap and "is this task captured". `tests/host/test_captured_state.c` is listed in `TESTS` of `tests/host/Makefile`, and `make -C tests/host test` passes. The test asserts at least these cases (states that differ must be told apart by distinct return values):
  - (a) Task A captured: `is_captured(A)` is true and `is_captured(B)` is false.
  - (b) After `leave(A)`, `is_captured(A)` is false.
  - (c) While A holds a run, B's acquire returns a BUSY result.
  - (d) While A holds a run, A's own acquire returns a NESTED result.
  - (e) After `reap(A)` (host task deleted mid-run), `is_captured(A)` is false and B's acquire succeeds.
- [ ] **AC3** — Only the run owner unwinds. `duneos_exit` longjmps only when AC1's predicate is true for the caller. Any other task, a spawned app included, takes the `duneos_supervisor_app_exited` path, even while another task is captured. Verified by AC2 (a) and by reading `duneos_exit`.
- [ ] **AC4** — Spawned apps can create threads during a captured run. `api_pthread_create` returns `EPERM` only to the captured task itself. A spawned app's `pthread_create` while another task is captured reaches `duneos_supervisor_pthread_create`. Verified by AC2 (a) and by reading api.c.
- [ ] **AC5** — Reaping a host task clears all captured state. When supervisor.c deletes a task that is the captured owner (the path at supervisor.c:660-662), all of the following are cleared: the owner record, the checkpoint pointer and the run lock. The next captured run from another task is then accepted. Verified by AC2 (e) and by reading the reap path. It must not leave a mutex held by a deleted task.
- [ ] **AC6** — A second shell is refused with a distinct status. While one task holds a captured run, another task's call to either runner returns a status that differs from the stack-guard refusal (`ESP_ERR_NO_MEM`). `shell_cmds.c` prints a message for that status that is not `"not enough stack…"` (e.g. `"<cmd>: busy, another shell is running a command"`) and returns non-zero. Verified by reading `shell_cmds.c` and by AC2 (c).
- [ ] **AC7** — Same-task nesting is still refused. A nested captured run from the task already captured is refused without deadlock, with the NESTED status from AC2 (d). This holds for both runners.
- [ ] **AC8** — The exit code a shell reads is the one its own run produced, even if another task starts a captured run between the end of that run and the read. The design must make that true, for example a per-task record or reading the code before the lock is released. Verified by reading loader.c: there is no unlocked window in which another run can overwrite the code read by `duneos_loader_get_captured_exit_code` for the calling task. Alternatively, if Q2 picks an API change, by its new signature.
- [ ] **AC9** — No ABI change unless Q2 says otherwise. `DUNEOS_ABI_VERSION` in `abi.h` and the symbol names and signatures at symbols.c:328-330 are unchanged. Verified by `git diff`.
- [ ] **AC10** — `idf.py build` (or `dbt flash kernel --build-only`) passes with no new warning for `m5stack-cardputer`. `python tools/dbt.py buildall` passes, covering `shell_core` and the shells.
- [ ] **AC11** — LEG-37 budget. The captured runners and `duneos_exit` add no new stack locals or call frames on the shell's stack beyond what the per-task lookup needs. The PR description states the frame-size delta, measured with `-fstack-usage` or `objdump`, for both runners and for `duneos_exit`. The on-board run (`run test_crash` and a spawned `test_exit` while `usb_shell` + `telnet_shell` run bins on `cardputer-net`) is a post-merge PO check, not a merge gate.
- [ ] **AC12** — ADR 016's "Mechanism" section is updated, either amended or given a dated addendum. It records the per-task decision, the busy-versus-nested statuses and reap-time cleanup.

## Out of scope
- Allowing truly concurrent captured runs: one table entry per shell, each with its own `jmp_buf`. Serialisation stays; see Q1.
- PERM-01's FS_WRITE logic (`current_owner`, fs_perm.c), apart from reusing its attribution.
- Generated files from bspgen, profiles and `init.yaml`.
- Spawned-mode dispatch (`heap_size > 0`), shellpipe and fd-1 handling (SHELL-01).
- Board validation before merge (post-merge, per the PO).

## Risks
- **LEG-37.** The runner and `duneos_exit` run on the shell's stack. One extra frame or local near `lfs_bd_crc` overflowed once before. The streamed runner already checks for 4096 B free (`CAPTURED_MIN_STACK`), but the buffered one does not.
- **Reap ordering.** Clearing the lock or checkpoint must happen after the host task is deleted, not before. Otherwise a still-running captured body could longjmp to a cleared pointer: `duneos_loader_captured_longjmp` spins forever on a NULL env (loader.c:85-86). The kernel must keep not including `loader.h`, so cleanup crosses the existing `s_loader_ops` callback boundary.
- **Mutex recovery.** You cannot `xSemaphoreGive` a FreeRTOS mutex held by a deleted task from another task. The fix may need a different primitive or ownership record, which is the Builder's choice. Watch for priority-inheritance side effects.
- **Behaviour change.** Spawned apps that relied on being refused `pthread_create` during a captured run start creating threads. That is intended, but it adds heap pressure (no PSRAM, about 50-80 KiB free).

## Open questions
- Q1 — What should the second shell do when another holds the captured run? Options: (a) fail fast with a distinct BUSY status; (b) block with a bounded timeout (e.g. 2 s), then BUSY; (c) per-task table that allows true concurrency.
  Default: (a). It keeps one `jmp_buf`, adds no wait on a shell's input path and needs the smallest stack. (c) multiplies RAM and complexity for a case found only on `cardputer-net`.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — How should the exit code reach the shell (AC8)? Options: (a) keep `duneos_loader_get_captured_exit_code()`, returning the calling task's last code, with no ABI change; (b) add an out-parameter to the runners, which changes an exported signature and bumps `DUNEOS_ABI_VERSION`.
  Default: (a). It meets AC9 and needs no change to captured apps.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Is reap-time cleanup (AC5) part of EXIT-01 or a separate item? It is the same captured state and the per-task fix only half-solves it: the decision is fixed, but the lock still leaks.
  Default: in scope. Without it, one captured crash disables captured runs for every shell until reboot.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should the buffered runner `duneos_loader_run_captured` get the same `CAPTURED_MIN_STACK` guard as the streamed one?
  Default: no. It is a separate LEG-37 concern; record it in ROADMAP rather than widening this spec.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

