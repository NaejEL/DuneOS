# ADR 060 — A stop is a request, completed at a safe point; the kernel owns select registrations

**Status:** Proposed · 2026-12-16 — accepted once TWDT-01's board run (spec "Board run") is recorded.

## Context

On the T-Embed, `stop launcher`, then `run -b` and `kill` of settings, wifi, snake and radar, then `start launcher`, reset the board on the task watchdog, three times. The chain, confirmed from the code and against ESP-IDF v6.0.1:

- A kill deleted the target task wherever it was. Every app spends most of its time in `select()` on its input fd, and the supervisor outranks it on core 0, so the kill almost always landed inside `select()`.
- devfs holds `DEVFS_MAX_SELECTS` (4) select registrations, freed only by `devfs_end_select` in the selecting task's own `esp_vfs_select` epilogue, which a deleted task never reaches. Each kill leaked one registration for good.
- With the table full, `devfs_start_select` fails and `esp_vfs_select` returns `-1` at once with `errno` `EINTR` (`vfs_calls.c`, the `start_select` error branch), without waiting.
- launcher, settings, wifi and wifiscan read `select() <= 0` as a timeout and `continue`: a priority-2 loop with no wait on core 0 starves IDLE0, and five seconds later the task watchdog resets the board.

## Decision

1. **The kernel owns the registrations.** The devfs select table is a pure module (`dev_select.c`); each entry records its owning task. After every `osal_task_delete()` in `supervisor_task` the supervisor reaps the deleted task's entries (`duneos_dev_select_reap_task`), whatever the exit: kill, Ctrl-C, crash, app WDT, stack overflow. A reaped entry is never notified again. The table stays at 4: only live selects count, and the first refusal of an exhaustion episode is logged with the holders' names.
2. **A stop is a request.** Stop and restart by name, `duneos_child_stop` and the stop of a dead parent's child mark the slot stop-pending and wake the task (a trigger on its select registration). The kernel wrappers behind `select`, `usleep`, `sleep`, `nanosleep` and `duneos_recv` are the safe points: a task with a stop pending leaves through `duneos_exit(0)` there, holding no driver lock and with no SPI transfer in flight. The stop's code (143 by name, 130 for Ctrl-C) stays in the child record, as before.
3. **Bounded fallback.** A task that reaches no safe point within `DUNEOS_STOP_GRACE_MS` (1000 ms, a define in `supervisor_policy.h`) is deleted as before; the WDT timer (500 ms period) notices, so the forced path takes 1.0 to 1.5 s. Crash, app-WDT and stack-overflow exits stay immediate. The decision is pure (`duneos_supervisor_stop_decide`).
4. **Apps do not spin on a select error.** `duneos_input_select` (`sdk/input/libinput_fd.c`) waits out the caller's timeout when `select` fails. Every app loop that read `<= 0` as a timeout uses it; `tools/dbt/tests/test_select_error_no_spin.py` refuses a raw `select(...) <= 0` in `apps/user` and `sdk`.
5. **Diagnostics.** The task-WDT ISR hook writes an RTC_NOINIT record (starved tasks, running task per CPU) that the next boot prints after `previous reset: task watchdog`. The supervisor logs how each stop ended: at a safe point after N ms, or forced after the grace period.

## Consequences

- No ABI change: the exported names and signatures are the same; they point at kernel wrappers. `DUNEOS_ABI_VERSION` is untouched.
- A kill is asynchronous for up to the grace period: `start <name>` right after `kill <name>` may answer "already running".
- A forced delete inside `select` still leaks `esp_vfs_select`'s own allocations (a semaphore and per-VFS fd sets in the kernel heap), and one inside a display flush can leave the framebuffer mutex held. Both are now the exception; the forced-stop warning makes them visible.
- An app's pthreads are not stopped with it (the supervisor logs a warning when some are left). Out of scope here.

## Addendum — poll() is a safe point too

`poll()` (exported since ABI 8) is a translation onto `select()`: it runs the pending-stop check before and after the wait, so a task blocked in `poll()` is woken by the same trigger on its select registration and leaves through the same exit path. It shares the four devfs registrations with `select()`. When the `select()` under it fails at once, `poll()` waits out the caller's timeout (100 ms when it asked to block) before it returns `-1`, so a loop that reads `poll() <= 0` as a timeout does not spin either.

## Alternatives considered

- **Raise `DEVFS_MAX_SELECTS`.** Hides the leak and moves the cap; the first kill loop that outlasts it resets the board again.
- **Fix only the apps.** The kernel would still leak a registration per kill and deny select to every later app.
- **Make `esp_vfs_select` blocking when `start_select` fails.** It is ESP-IDF code; the failure is reported by design.

## Addendum — SHOTS-01: a forced stop waits out an I/O section on /sd

Board run, CardPuter: `kill snake` while `shot arm` was active was forced after 1000 ms (armed, snake spends its frame in `/dev/shot0` writes, each an SD write, and reaches no `select` in time). The delete landed inside the FAT write path; the next SD access found the command-stream lock (`s_sd_bus`, held per SD command in `sd_transaction_guarded`) or the FAT mutex owned by a dead task, and the `sd/xfer` liveness section the dead task had entered never ended: reboot, `previous reset: liveness watchdog, section 'sd/xfer'`. The hazard is general, not shot's: any app deleted inside `write`, `read`, `open` or `close` on `/sd`.

- **Kernel I/O section.** `duneos_supervisor_io_enter/leave` (per-slot depth). The read, write, open and close wrappers of the symbol table and of the API table open one when the fd (`sd_admin_fd_on_sd`) or path is on `/sd`; `/dev/shot0` opens one around everything it does on the card. While a slot is inside a section, the supervisor's timer does not force its stop (`duneos_supervisor_stop_force_allowed`), for at most `DUNEOS_STOP_DEFER_MAX_MS` (4000 ms from the request, under the 5 s `sd/xfer` liveness budget). `io_leave` is itself a safe point, after the locks are released.
- **Shot polls the request.** `shot_write` checks `duneos_supervisor_stop_pending()` between rows and returns `-EINTR`; the leave then exits the app at once, so an armed app stops at the request instead of at the deferral limit.
- **Why not a kernel copy and writer task (b).** It needs a buffer of an area's size (up to a full 64 KB frame on the CardPuter) or a queue, against about 25 KB of free heap there; the section costs 4 bytes per slot.
- **Not covered.** Path operations (`unlink`, `rename`, `mkdir`, `rmdir`, `readdir`, `stat`) are exported straight from the libc and take no section; they are short (one directory entry) and tracked in ROADMAP (SHOTS-01 follow-up). The limit past 4 s is a genuinely stuck card, which is the liveness watchdog's case.
