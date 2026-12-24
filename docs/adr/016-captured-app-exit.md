# ADR 016 — Captured-app exit semantics

**Status:** Accepted · 2026-05-20

## Context

DuneOS runs apps in two modes:

1. **Spawned** — `duneos_supervisor_launch(path)` creates a dedicated FreeRTOS task and slot for the app. The app owns its task; `duneos_exit(N)` ends the task and releases the slot. This is how `init.yaml` services run.

2. **Captured** — `duneos_loader_run_captured(app, &buf, &len)` loads the app into RAM, points fd 1 at a buffer-collecting sink (since SHELL-02; see the addendum), calls `app->entry()` **as a regular function in the caller's task**, then reads back the captured output. This is how a shell runs `ls`, `gpio`, `i2cscope`, or any other bin-style command — the shell task itself executes the app's `app_main()`, no new task is created.

The two modes share the same `app_main()` entry, the same `<duneos/libdune.h>` API, the same `duneos_exit(N)` function. **The semantics of `duneos_exit(N)` differ catastrophically between them**, and that's the bug:

```c
void duneos_exit(int code) {
    duneos_supervisor_app_exited(code);
    while (1) {}
}

void duneos_supervisor_app_exited(int code) {
    /* ... xQueueSend to s_exit_queue ... */
    vTaskDelete(NULL);   // "kill the CURRENT task"
    while (1) {}
}
```

In a spawned app, "the current task" is the app's own task — correct.

In a captured app, "the current task" is the **shell task**. `duneos_exit(N)` kills the shell. The supervisor sees the shell die, restart-policy `always` kicks in, the shell respawns, and from the user's terminal the symptom is *"every time I run gfx_demo, my shell restarts."* The root cause that surfaced this — `malloc(64800)` failing in `gfx_demo` because no `heap_size:` was declared — was correct behaviour from `gfx_demo`, but the resulting `duneos_exit(1)` propagated as a shell kill instead of an error return.

This is a footgun. Apps written assuming POSIX `exit()` semantics ("end my process, leave my parent alone") get a destructive surprise the first time they fail under capture.

## Decision

`duneos_exit(N)` detects captured mode and unwinds back to the loader via `setjmp`/`longjmp` instead of killing the task. The shell survives; the app's exit code propagates to `loader_run_captured()`'s caller; output capture still works.

### Mechanism

```c
// kernel/duneos_loader/src/loader.c
static jmp_buf  *s_captured_jmp  = NULL;   // protected by s_captured_lock
static int       s_captured_code = 0;

int duneos_loader_run_captured(duneos_app_t *app, char **buf, size_t *len)
{
    jmp_buf env;
    osal_mutex_lock(&s_captured_lock);     // prevent nested captured runs
    s_captured_jmp  = &env;
    s_captured_code = 0;

    int val = setjmp(env);
    if (val == 0) {
        /* First entry: redirect stdout, run app. */
        capture_redirect_stdout();
        app->entry();
        s_captured_code = 0;               // app returned normally
    }
    /* setjmp returns non-zero when duneos_exit() longjmps back to us; the
     * exit code was stored in s_captured_code before the jump. */

    capture_release_stdout();   // fd 1 is not restored, see Consequences
    s_captured_jmp = NULL;
    osal_mutex_unlock(&s_captured_lock);

    return read_capture_buffer(buf, len, s_captured_code);
}

// kernel/duneos_kernel/src/supervisor.c
void duneos_exit(int code)
{
    if (s_captured_jmp != NULL) {
        s_captured_code = code;
        longjmp(*s_captured_jmp, 1);       // never returns; unwinds to setjmp
    }
    duneos_supervisor_app_exited(code);    // spawned mode — kills the task
    while (1) {}
}
```

`s_captured_jmp` is a single global because **captured runs do not nest**: a captured app calling `duneos_loader_run_captured` from inside its `app_main` would corrupt the jmp_buf and is therefore explicitly forbidden by `s_captured_lock`. The mutex returns `EBUSY` to a nested attempt; the inner caller sees the error and reports it. *Superseded by EXIT-01: see the 2026-12-10 addendum below for the per-task record that replaced this global.*

#### Addendum 2026-12-10 — decided per task (EXIT-01)

The sketch above keys the decision on a global: `duneos_exit` unwinds whenever *some* task is captured. With two shells (`usb_shell` + `telnet_shell` on `cardputer-net`) or a spawned app running beside a shell, that longjmps a task onto another task's `jmp_buf`, and `pthread_create` was refused to every task during any captured run. As shipped since EXIT-01:

- **The captured run is the supervisor's record**, not the loader's: `s_cap` in `supervisor.c`, a `duneos_captured_state_t` (`kernel/duneos_kernel/src/captured_state.c`, pure, host-tested by `tests/host/test_captured_state.c`) under a spinlock. It holds the run's holder, the task inside the app body with its manifest (PERM-01's attribution), the checkpoint and the last exit code of each task. The loader brackets the run with `duneos_supervisor_captured_acquire` / `_enter(m, &env)` / `_leave` / `_release`.
- **One per-task predicate.** `duneos_captured_is(state, self)` is true only between that task's enter and leave. `duneos_exit` longjmps only then; any other task, a spawned app included, takes `duneos_supervisor_app_exited` even mid-capture. `api_pthread_create` refuses `EPERM` to that task only.
- **Busy versus nested.** Runs stay serialised, one `jmp_buf`, fail-fast. Acquire returns `-EBUSY` when another task holds the run and `-EDEADLK` when the caller already does; the runners map them to `ESP_ERR_TIMEOUT` and `ESP_ERR_INVALID_STATE`, both distinct from the stack guard's `ESP_ERR_NO_MEM`, and `shell_core` prints "busy, another shell is running a command" for the first.
- **Exit code per task.** `leave` records the code under the calling task before the run is released, and `duneos_loader_get_captured_exit_code()` reads the caller's own record, so another shell's run cannot overwrite it. No ABI change.
- **Reap-time cleanup.** When `supervisor_task` deletes a host task that crashed mid-run, it drops that task's run, checkpoint and exit code, after `vTaskDelete` so a still-running body can never longjmp to a cleared checkpoint. The lock is an owner record rather than a FreeRTOS mutex because a mutex held by a deleted task cannot be given back by another one.

**2026-12-10 — only slot tasks hold the run (SUP-02).** Reap-time cleanup runs only when `supervisor_task` deletes a slot task, so a non-slot task that held the run and then died — a pthread calling the exported `pthread_exit` inside the app body, or a task IDF deletes — left it held, and every shell got `ESP_ERR_TIMEOUT` ("busy") from then on. A thread-exit hook (pthread key destructor, FreeRTOS TLS deletion callback) was rejected: it depends on IDF's destructor timing and covers pthreads only. Instead acquire refuses any task that is not an active slot's task with `-EPERM`, leaving the record untouched, and both runners return `ESP_ERR_NOT_ALLOWED`, distinct from busy and nested. Every in-tree captured run already came from a slot task (`usb_shell`, `uart_shell`, `telnet_shell`, `g_shell` through `shell_core`). The same change gave the buffered `duneos_loader_run_captured` the streamed runner's `CAPTURED_MIN_STACK` guard (LEG-37), and found that guard had never measured anything: it read the stack base through `vTaskGetInfo()`, compiled only under `configUSE_TRACE_FACILITY`, which no board enables, so it returned `SIZE_MAX` and never refused. It now reads `xTaskGetStackStart()`, an unconditional IDF addition ([spec](../../specs/SPEC-sup-02-supervisor-hardening.md)).

### Shell auto-dispatch (spawned vs captured)

A subtler form of the same footgun: an app with a non-trivial heap allocation runs in captured mode and crashes silently because captured runs *don't honour `heap_size:` in the manifest* — they have no per-slot heap. The malloc fell back to the global kernel heap, which on a 320 KiB DRAM board is too fragmented to satisfy a 64 KiB request. *Since TLSF-02 a captured run is served from a fixed 8 KiB pool instead (the kernel heap only where none was carved; PSRAM boards carve one since TLSF-03, see the addendum below): a 64 KiB request now fails at once with `ENOMEM`, the same reason to declare `heap_size`.*

The shell's bin dispatch (`try_run_bin` in `apps/system/shell_core/shell_cmds.c`) therefore inspects the manifest after loading and **promotes the app to spawned mode if `manifest->heap_size > 0`**:

```c
const duneos_app_manifest_t *m = duneos_loader_get_manifest(app);
if (m && m->heap_size > 0) {
    duneos_loader_unload(app);
    duneos_supervisor_launch(path);   // spawned mode honours heap_size
    /* wait for the spawned app to exit */
    return;
}
duneos_loader_run_captured(app, ...);  // captured fast-path
```

This makes `heap_size: 81920` in `gfx_demo`'s manifest the user-facing toggle that switches the app to spawned execution. Side effect: spawned apps don't capture stdout — which is fine for graphical apps that draw rather than print, and is implicit in the very fact that they declared they need a heap.

The captured fast-path (no `heap_size`) keeps the cheap-and-fast model for shell utilities (`ls`, `cat`, `gpio`, …) that fit in the captured pool (8 KiB on the CardPuter, 32 KiB on PSRAM boards, TLSF-03).

### App-author contract

While the pool is lent, every allocation owned by the shell's slot is served from it, host pthreads of the shell included, and the pool is reset when the run ends. A task of the shell that allocates during a run must not keep that pointer past it: after the reset it classifies as orphan and `free` ignores it.

Captured apps must respect three constraints because the implementation cannot enforce them safely:

1. **No `pthread_create()` from captured mode.** A spawned thread inside the shell's task does not stop when `duneos_exit()` longjmps back — it keeps running, references heap that the loader is about to free, and corrupts the shell. The exit hook detects this if `s_thread_count > 0` and panics with a clear message rather than corrupting silently.

2. **Free what you allocate before exiting.** longjmp does not run destructors or `atexit` handlers. Heap allocations made from `app_main` and not freed before `duneos_exit` (or `return`) leak into the shell's slot heap. The shell's per-app heap eventually OOMs after enough captured runs misbehave. The loader's `app_unload()` releases the .dap-loaded sections (code, data, bss) regardless, so the leak is bounded to what the app `malloc`'d.

3. **Close every fd you open.** Same logic: longjmp keeps the fds alive. The shell's fd table fills up.

These are documented in `<duneos/libdune.h>`. Apps that need to spawn long-running work should be launched via `duneos_supervisor_launch` (spawned mode), not captured.

### Spawned mode is unchanged

`duneos_supervisor_launch` apps continue to call `duneos_exit(N)` and get the existing semantics: task deletion, slot cleanup, restart policy applied. Their task is not the captured one (per-task since EXIT-01, see the addendum) — `duneos_exit` falls through to `duneos_supervisor_app_exited` as before.

## Consequences

- **The footgun is removed.** A captured `gfx_demo` that fails to alloc its back-buffer prints an error, exits with code 1, the shell prints `bash: gfx_demo: exit 1` (or equivalent), and life continues. No restart loop, no surprise.

- **Output capture remains functional.** Both the return and the longjmp path go through the same release step. Stdout is not restored: the fd table is global and shared by every task. Since SHELL-02, fd 1 is bound once to `/dev/shellpipe` and stays there (see the SHELL-02 addendum); the per-run close/`/dev/null` placeholder of SHELL-01 is gone.

- **Captured-app authors have a clear contract.** Documented in libdune.h header + a short blurb in CLAUDE.md. The list (no pthread, free your stuff, close your fds) is short enough to remember.

- **Implementation cost is small.** ~30 lines in loader.c + ~5 lines in supervisor.c. No change to the ABI, no change to apps that don't misbehave. `setjmp`/`longjmp` are part of PicoLibc; no extra dependency.

- **Tracking malloc/fds for automatic cleanup is left for later.** A future enhancement could record what an app opens/allocates during a captured run and reverse it on longjmp. That's a separate ADR if/when the leak becomes a problem in practice. Today the small per-shell heap caps the worst case; the shell auto-recovers via restart if it OOMs.

- **`atexit` is not supported in captured mode.** PicoLibc registers atexit handlers in a global table; longjmp bypasses them. We don't expose `atexit` to apps anyway, so this is just a documentation note.

## Alternatives

- **Forbid `duneos_exit()` in captured apps, document it as undefined behaviour** — rejected. Apps share source between captured and spawned use; making `duneos_exit` mode-dependent is exactly the trap we're trying to remove. The same code that fails as a spawned daemon should fail predictably as a captured command.

- **Force apps to use a new `duneos_app_return(N)` for captured exit** — rejected. Doubles the API surface; apps end up checking which mode they're in and dispatching. The whole point is that `duneos_exit` should Just Work.

- **Move the longjmp into a kernel-side syscall via `duneos_api_t`** — rejected. setjmp/longjmp live in the libc; the kernel-side state (`s_captured_jmp` pointer) is set inside the kernel by the loader before calling app code. The arrangement above already has the kernel/userspace boundary clean: app calls `duneos_exit` (kernel symbol), kernel reads its own state, kernel calls libc's longjmp on the kernel-stored env. No new ABI.

- **Always spawn a task for every app, kill captured mode** — rejected. Captured mode exists to let the shell read an app's output cheaply (no IPC). Replacing it with spawn + pipe + wait works but turns every `ls` into a multi-task dance with measurable latency. Captured is the right model; it just needs correct exit semantics.

- **Implement `wait()` POSIX-style and let captured apps run in a sub-task** — rejected for now. Demands a real process model (lightweight task + dedicated heap + fd table per app). Significant work, not necessary to fix the immediate bug. Could become a real Phase if multi-task captured runs ever matter.

## Addendum — SHELL-02: fd 1 is bound once

SHELL-01's model closed fd 1 after every captured run and reopened `/dev/null` on it, which relied on `open()` landing on the lowest free fd every time. On hardware one failed open left fd 1 free for good: the next run's redirect target or pipe scratch file took fd 1 and was then written back into shellpipe (empty output), and a restarted `usb_shell` console was closed as "stdout".

The model is now:

- `/dev/shellpipe` is bound to fd 1 on the **first** captured run (`stdout_bind()` in `kernel/duneos_loader/src/captured_stdout.c`), replacing whatever held fd 1 then. A bind that fails is refused with its errno logged once, leaves fd 1 as it was, and is retried by the next run. A healthy run does not touch fd 1 afterwards.
- A run only switches the sink the device forwards to. With no sink, writes are dropped. The buffered `duneos_loader_run_captured` uses a sink that collects into a heap buffer (`out_buf` / `out_len` unchanged); `/tmp/.duneos_stdout` is no longer used.
- fds a captured app opens and leaves open are closed when the run ends, by return and by the `duneos_exit` longjmp alike. The supervisor snapshots the shell slot's tracked fds at `captured_enter` (`duneos_captured_fd_snapshot`) and closes the difference at `captured_leave`; the shell's own fds opened before the run stay.
- `shell_open_above_stdio()` never returns fd 0, 1 or 2: a target that lands there is closed and refused with `EMFILE`.
- The shell's `exit` builtin closes the console fd before `duneos_exit`, so the supervisor no longer logs it as a leaked fd.

- Each run first probes fd 1 (`DUNEOS_SHELLPIPE_IOC_PROBE`). An app that closed or `dup2`'d over fd 1 gets it rebound with one warning.
- The bind never frees fd 1 (STDOUT-BIND-01). Closing it and opening the device expecting the lowest free fd let another task's `open()` take fd 1 in the gap, or a second shell's first bind, and the run was refused (`ps: cannot start (Not supported)`, `stdout: expected fd 1, got 12`). The loader now opens `/dev/shellpipe` first, puts it on fd 1 with the fd table's `dup2` (the old file is detached and the new one installed in one critical section) and closes the temporary fd; when the open itself lands on a free fd 1 there is nothing more to do. It needs one spare fd while it runs: with all 64 taken the run is refused with `EMFILE` and fd 1 keeps what it had. What fd 1 named is closed by that `dup2` when it was the file's last fd.
- At boot fd 1 is not a dedicated stdout: ESP-IDF's first console open takes fd 0 for the device, then fd 1 for the `stdin` stream and fd 2 for `stdout` and `stderr`, all console passthrough entries. Replacing fd 1 therefore closes one of two references to the console and leaves the device open.
- The app-facing `dup2` replaces its target the same way (one atomic table operation) and touches nothing when the source fd is not open.
- The buffered sink's collector is shared state guarded by a mutex, since other tasks can write fd 1 while the sink is set.

Risk, accepted (same as SHELL-01): ESP-IDF's own stdout output (`E (…)` lines on `stdout`) goes to fd 1. Before the first captured run that is the boot console; after it, fd 1 is `/dev/shellpipe`, so such lines are dropped between runs and land in the captured output (or the streamed sink) during a run. Writes to fd 1 from tasks other than the captured one are not filtered.

## Addendum — TLSF-03: the captured pool on PSRAM boards (2026-12-13)

PSRAM boards have no app arena, so TLSF-02 carved no pool there and a captured run allocated from the kernel heap: on the T-Embed a leaking bin lost about 36 KB of PSRAM per run. The pool is now carved on those boards too: `duneos_cappool_source()` (pure, host-tested) picks the arena (no PSRAM, arena at least 4x the request), external RAM (PSRAM, `OSAL_MEM_EXTERNAL`) or none. `CONFIG_DUNEOS_CAPTURED_POOL_KB` defaults to 32 with `SPIRAM`, 8 otherwise. The lend, reset and take-back cycle is unchanged. If the PSRAM carve fails the kernel logs one `klog_w` and the run uses the kernel heap, as before; internal RAM is never spent silently.

A pool outside the arena is a block of the kernel heap by itself, so a pointer kept past the run must not classify GENERAL (it would reach `multi_heap_free` and corrupt the heap): `duneos_app_heap_classify_cap` classifies a pointer in the captured pool range ORPHAN whenever the pool is not lent to the caller.

Assumption (no DMA guarantee): pool memory on a PSRAM board is not DMA-capable. Captured mallocs already landed in PSRAM before, and the kernel's SPI path goes through ESP-IDF `spi_master`, which is expected to bounce such buffers; nothing in the repo verifies that bounce. An app that needs DMA-capable memory declares `heap_size` and is spawned.

## Addendum — SHELL-SPAWN-01: the shells no longer capture (2026-12-15)

The "always spawn" alternative rejected above is now taken for the in-tree shells ([059](059-shell-spawn-and-wait.md)): a shell starts every command as a foreground child in its own task, because the shell's stack (20 KiB, spilled to the kernel heap on the CardPuter) and `/tmp` pipelines cost more than a task per command. The captured API, `captured_state.c`, the `duneos_exit` longjmp, SHELL-02's fd reclaim and the `pthread_create` `EPERM` rule are unchanged and still exercised by `qemu_captured`; nothing in-tree calls them otherwise.

## Addendum — POSIX-03: the new thread objects in a captured run

The contract block of `libdune.h` gains one line and no rule changes. `pthread_create` is still `EPERM`, so a captured run has one thread and the new objects (`pthread_cond_*`, `pthread_rwlock_*`, keys, semaphores) are harmless in it: it may use them under the existing "close what you open" rule, and destroys what it initialised. `pthread_exit` and `pthread_self` on the captured task answer for the shell's slot task: `pthread_exit` goes through `duneos_exit(0)`, which unwinds to the loader's checkpoint, so the shell survives it. Only the QEMU payload runs captured.


## Addendum — POSIX-04 (signals)

A handler cannot be installed from a captured run: `duneos_signal_register` returns `EPERM` (ADR 064). A default or ignored disposition is accepted and stores nothing.

## Addendum — ESP-IDF 6.1: stdin, stdout and stderr are fds 0, 1 and 2 (2026-12)

ESP-IDF 6.1 opens its three streams in `esp_libc_init_global_stdio()`: stdin is fd 0, stdout fd 1 and stderr fd 2, each a separate open of `/dev/console` (6.0 gave fd 0 to the device, fd 1 to stdin and fd 2 to stdout and stderr). The bind of this ADR therefore replaces stdout itself: after the first captured run every ESP-IDF log line written through stdout would land in `/dev/shellpipe`, in the output of whatever command is running.

The log no longer goes through stdout. Boot installs a log writer (`platform/esp_idf/duneos_entry/console_log.c`, `esp_log_set_vprintf`) that writes each line to the console through an esp_vfs handle of its own, opened once and in no table an app or the loader can reach. fds 0 to 2 keep the numbers this ADR relies on; what changed is that nothing the kernel logs depends on fd 1. `tests/host/test_console_log.c` models the 6.1 order, the first bind and a log line from another task and from the child's own task. The USB console boards replace the writer with their CDC one, as before.
