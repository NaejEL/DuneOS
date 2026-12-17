# ADR 064 — Signals are stop requests delivered at safe points

**Status:** Proposed · 2026-12-17 — accepted once the POSIX-04 board run passes (`specs/SPEC-posix-04-env-and-signals.md`, AC12-AC14).

## Context

DuneOS has no MMU and no preemptive delivery onto an app's stack. ADR 060 already turned a stop into a request completed at a safe point (the `select`, sleep, `duneos_recv` and wait wrappers) and forced after `DUNEOS_STOP_GRACE_MS`. Apps now want `signal`, `sigaction`, `raise`, `kill` and an environment a spawned child inherits.

## Decision

- A signal is a stop request that names its number. Delivery happens only at a safe point, on the app's own task. SIGKILL, and any signal without a handler, ends the instance with code 128 + the number (130, 143, 137, 134); a handler registered with `signal`/`sigaction` runs there instead, and the call that was waiting returns `EINTR` (sleeps report the time left; `select`/`poll` keep ready descriptors over a late delivery).
- The deadline is never refusable. A handler or `SIG_IGN` does not cancel the request: the watchdog timer still forces the stop after the grace period.
- The signal table lives in libdune; the kernel holds only the dispatcher address and the caught and ignored masks (`duneos_signal_register`). `kill` reaches the caller's children with 0, SIGINT, SIGTERM and SIGKILL. Handlers cannot be installed in a captured run (`EPERM`).
- Not provided: masks, pending sets, `sigsuspend`/`sigwait` and the real-time calls (`ENOSYS`), `alarm`, `pthread_kill`, `pthread_sigmask`, `sigsetjmp` (absent).
- The environment is app state: libdune's `environ`, `getenv`, `setenv`, `unsetenv` (PicoLibc's leak, so they are not linked in). The kernel reads the app's `environ` through the loader (`get_environ` op) and hands a bounded snapshot (512 B, `E2BIG`) to the child at spawn.
- libdune carries the libc's `__retarget_lock_*` over pthread mutexes so libc functions that need a lock link in the app; the calendar-time slice reuses it.

## Consequences

- No ABI struct change; three new exports (`kill`, `pause`, `duneos_signal_register`), inside the series bump to 10.
- A tight loop with no safe point cannot be signalled, only forced after the grace period, as before.
- The stop path and spawn changed: LEG-37 applies, the board run is required.
