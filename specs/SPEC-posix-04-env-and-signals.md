Status: APPROVED (owner, 2026-12-17: defaults)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/child_table.c, kernel/duneos_kernel/src/vfs_poll.c, kernel/duneos_kernel/src/posix_signal.c, kernel/duneos_kernel/src/posix_env.c, kernel/duneos_kernel/include/duneos/api.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/supervisor_policy.h, kernel/duneos_kernel/include/duneos/child_table.h, kernel/duneos_kernel/include/duneos/posix_signal.h, kernel/duneos_kernel/include/duneos/posix_env.h, kernel/duneos_kernel/CMakeLists.txt, libdune/src/**, tools/dbt/libc_pure.yaml, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/libc_layout.json, tools/dbt/libclayout.py, tools/dbt/tests/**, tests/host/**, apps/user/test_posix_env/**, apps/user/test_posix_signals/**, apps/system/shell_core/shell_cmds.c, docs/dev/posix-conformance.md, docs/dev/the-sdk.md, docs/dev/abi.md, docs/dev/writing-an-app.md, docs/user/**, docs/adr/016-captured-app-exit.md, docs/adr/059-shell-spawn-and-wait.md, docs/adr/060-stop-is-a-request.md, docs/adr/064-*.md, docs/adr/README.md, .github/workflows/ci.yml, CHANGELOG.md, ROADMAP.md, CLAUDE.md
Depends on: SPEC-osal-03-picolibc (delivered in code, #221). The signal part depends on SPEC-posix-03 slice A, whose safe points (cond, sem, join, clock_nanosleep, the sleeps) are where a caught signal returns EINTR. The environment part depends on nothing and may land first (SPEC-posix-03 Q1).
Delivered when: `run test_posix_env` (AC12) and the signal matrix (AC13) pass on the M5Stack CardPuter and the LilyGO T-Embed CC1101. Each board boots a kernel built from the PR branch and loads the test apps from SD. Results are recorded in the PR and in ROADMAP.md §6. LEG-37 applies: the stop path and child spawn change.

# SPEC — POSIX-04: environment and signals, minimal

## Context

All file:line references are to origin/main `ebea5a5c`.

**The roadmap item.** `ROADMAP.md:1145-1147` asks for:
- a per-app environment (`getenv`, `setenv`, `environ`), inherited from the launcher or shell, which SCRIPT-01 needs for exported variables;
- `kill`, `raise` and `sigaction`, delivered at safe points ("no async interruption without an MMU");
- `SIGTERM` and `SIGINT` mapped onto the supervisor's stop, and Ctrl-C in the shell onto the foreground child.

The target is PSE52, extended by need (`ROADMAP.md:1137`).

**Inventory today** (`docs/dev/posix-conformance.md`):
- `getenv`, `setenv`, `unsetenv`: absent (`:331, :332, :335`). `environ` is a variable, not a callable, so it has no row.
- Every `POSIX_SIGNALS` row is absent (`:307-325`) except `sleep`.
- `abort` is absent (`:87`), as are `strsignal` (`:185`) and `sigsetjmp`/`siglongjmp` (`:327-328`).
- `pthread_kill`, `pthread_sigmask` and `psignal` are "not declared by <signal.h>" (`:311-313`).

**What PicoLibc provides** (measured with `nm` on the toolchain PicoLibc 1.8.10, `esp-15.2.0_20251204`, the same upstream version as the vendored `third_party/picolibc`):

| Member | Defines | References |
| --- | --- | --- |
| `libc_stdlib_getenv.c.o` | `getenv` | `_findenv` |
| `libc_stdlib_getenv_r.c.o` | `_findenv` | `environ`, `strncmp`, `__retarget_lock_acquire_recursive`, `__retarget_lock_release_recursive`, `__lock___libc_recursive_mutex` |
| `libc_stdlib_setenv.c.o` | `setenv`, `unsetenv` | `environ`, `malloc`, `realloc`, `errno`, the same lock symbols |
| `libc_stdlib_environ.c.o` | `environ` (in `.data`, so an app global) | |
| `libc_signal_signal.c.o` | `signal`, `raise` | `_exit`, `errno` |

- No member defines `sigaction`, `sigprocmask`, `sigemptyset` or `kill`.
- Neither `symbols.c` nor `libdune/src` defines `__retarget_lock_*`, `_exit`, `environ` or any signal name (`grep` on both is empty).
- `libc_pure.yaml:1-6` admits a name only if it keeps "no kernel state: no stdio, no heap, no locale switch, no environment".

**How a child gets its context today.**
- The shell writes `/tmp/.exec_args` (cwd, argc, argv; `bin_args.h:6-24`, buffer `DUNEOS_EXEC_ARGS_BUF_SIZE` 512 at `:39`).
- `duneos_child_spawn_piped` renames it to `.exec_args.<pid>` for the new child (`supervisor.c:2253-2255`).
- The shell's variables are private to it: 12 entries × 192 B (`shell_cmds.c:595-627`). There is no `export` builtin (`grep` finds none).
- The launcher starts apps through `duneos_supervisor_launch` (`launcher.c:376`, exported at `symbols.c:471`). It is not a child spawn.

**How a stop works today** (ADR 060).
- A request marks the slot stop-pending (`slot_request_stop`, `supervisor.c:836-846`) and wakes the task's waiters (`duneos_vfs_task_wake`).
- At the next safe point, `duneos_supervisor_stop_point` calls `duneos_exit(0)`, and only for the slot's own task (`supervisor.c:848-862`). The safe points are:
  - `select`, `usleep`, `sleep`, `nanosleep` (`symbols.c:88-121`);
  - `poll` (`vfs_poll.c:72-88`);
  - `duneos_recv` (`supervisor.c:2480-2482`);
  - a `/dev` read returning EINTR (`symbols.c:294-299`);
  - `io_leave` (`supervisor.c:884-888`).
- Without a safe point within `DUNEOS_STOP_GRACE_MS` (1000 ms, `supervisor_policy.h:133`), the stop is forced (`supervisor.c:808-822`), deferred by up to `DUNEOS_STOP_DEFER_MAX_MS` (4000 ms, `:153`) inside an I/O section.
- Sources and the code each one leaves in the child record:

  | Source | Where | Child-record code |
  | --- | --- | --- |
  | Stop by name (`stop`, `kill` bins, `kill_cli`) | `supervisor.c:2383-2401` | 143 (`DUNEOS_CHILD_EXIT_TERM`, `child_table.h:22`) |
  | Ctrl-C on a foreground child or pipeline (`duneos_child_stop`) | `shell_cmds.c:305, :350`; `supervisor.c:2321-2346` | 130 (`DUNEOS_CHILD_EXIT_INTR`, `:21`) |
  | Restart by name | `supervisor.c:2361-2381` | |

- An app's pthreads are never stopped (ADR 060 Consequences; warning at `supervisor.c:1089-1091`).
- Child pids are per-parent handles from the child table (`child_table.h:33, :45, :71-72`). `getpid` does not exist (POSIX-05, `ROADMAP.md:1148`).

**Captured mode (ADR 016).** Only the QEMU payload runs captured (`libdune.h:40-54`). There, `duneos_exit` longjmps to the run's checkpoint (`supervisor.c:1947-1962`).

**ABI.**
- `DUNEOS_ABI_VERSION 9` (`abi.h:55`), before SPEC-posix-03's bump.
- `duneos_api_t` is made of nested sub-tables (`api.h:199-206`).
- The layout record (`tools/dbt/libc_layout.json`) holds no `SIG*` value and no `sigset_t` or `struct sigaction`.

## Scope

**1. Environment, per app instance.**

| Rule | Detail |
| --- | --- |
| Interface | `getenv`, `setenv`, `unsetenv` and the `environ` variable |
| Where it lives | in the app's own memory: `environ` is app data, strings come from the app's allocator (its pool or heap); the kernel keeps no environment for a running app |
| Channel | linked into the app or defined in libdune, never exported. `libc_pure.yaml`'s header rule is amended: an environment is app state, not kernel state |
| Locks | the PicoLibc lock layer these members need (`__retarget_lock_*`, `__lock___libc_recursive_mutex`) is provided app-side as real recursive locks; SPEC-posix-03 slice B reuses it |
| Inheritance | a child started by `duneos_child_spawn` / `duneos_child_spawn_piped` starts with a copy of its parent's environment as it was at the spawn call; later changes on either side are not seen by the other |
| Bound | the encoded environment handed to a child is at most 512 B (Q1); beyond, the spawn fails with `-E2BIG` and launches nothing |
| Other starts | an app started by `init.yaml`, `start`, the launcher (`duneos_supervisor_launch`) or a restart begins with an empty environment: `environ[0] == NULL` (Q2) |
| Captured run | begins with an empty environment; `setenv` allocates from the run's pool and dies with it |

**2. Signals, a minimal and honest subset.**

**Provided:**
- `signal`, `sigaction`:
  - `sa_handler` with `SIG_DFL`, `SIG_IGN` or a function;
  - `sa_flags` of 0 or `SA_RESETHAND` (Q9);
  - `sa_mask` is accepted and ignored, because delivery is never nested.
- `raise`, `kill`, `abort`, `pause` (Q7).
- `sigemptyset`, `sigfillset`, `sigaddset`, `sigdelset`, `sigismember`.

**Sources of a signal:**

| Source | Signal |
| --- | --- |
| Stop by name (`stop`, `kill` bin, a service restart) | `SIGTERM` |
| Ctrl-C (`duneos_child_stop`) | `SIGINT` |
| `kill(pid, sig)` on a live child of the caller, with `sig` ∈ {0, `SIGINT`, `SIGTERM`, `SIGKILL`} (Q5, Q6) | that signal |
| `raise(sig)` | any valid signal, delivered synchronously before `raise` returns |

**Delivery.**
- Only at a safe point, and only on the app's own task. A handler never runs on another task, in an ISR or on one of the app's pthreads.
- A caught signal runs its handler at the safe point. The interrupted call then returns its EINTR form:

  | Call | Result |
  | --- | --- |
  | `select`, `poll`, `usleep`, `nanosleep`, `read` on `/dev`, `sem_wait`, `sem_timedwait` | `-1`/`EINTR` |
  | `nanosleep` | `rem` holds the time left |
  | `sleep` | the seconds left |
  | `clock_nanosleep` | `EINTR` |
  | `duneos_recv` | `-1` |
  | `pthread_cond_wait`, `pthread_cond_timedwait` | 0, a spurious wakeup |
  | `pthread_join`, `pause` | `-1`/`EINTR` |

**Default actions.**
- `SIGINT` and `SIGTERM` end the app at the safe point, as today.
- `SIGKILL` cannot be caught or ignored. It ends the app at its next safe point, or by force after the grace period.
- `SIGABRT` with no handler (and `abort()`) ends the app.
- Any other signal raised with `SIG_DFL` ends the app, except those POSIX ignores by default (`SIGCHLD`, `SIGURG`, `SIGWINCH`).

**A stop is never refusable (Q4).** A handler or `SIG_IGN` on `SIGTERM`/`SIGINT` delivered by the system does not cancel the deadline. If the app has not exited `DUNEOS_STOP_GRACE_MS` after the request, the stop is forced as today.

**Exit codes.** The child record keeps 130 (`SIGINT`) and 143 (`SIGTERM`). An app ended by any other signal's default action exits with 128 + signal number: 137 for `SIGKILL`, 134 for `abort()`.

**Captured run.** Installing a handler (`signal`/`sigaction` with a function) fails with EPERM. `raise` with `SIG_DFL` ends the run with 128 + sig through the existing longjmp path.

**Refused.** The rule: a function whose POSIX contract has an error return is linkable and always fails with `ENOSYS`, so portable code links and can test it. A function with no error return stays unlinkable, so `dbt build` refuses the app (LOADER-01 / `symcheck`).

| Refusal | Names |
| --- | --- |
| `ENOSYS` | `sigprocmask`, `sigpending`, `sigsuspend`, `sigwait`, `sigqueue`, `sigtimedwait`, `sigwaitinfo` |
| Stay absent | `alarm` (Q8), `pthread_kill`, `pthread_sigmask` (not declared by the app's `<signal.h>`), `sigsetjmp`, `siglongjmp`, `psignal`, `psiginfo` |

**3. ABI.**
- **One bump** (`DUNEOS_ABI_VERSION` +1 over the value SPEC-posix-03 leaves).
- The kernel learns which signal an app catches or ignores, and `kill` is a kernel entry. The handler table itself stays in the app.
- The layout gate records the `SIG*` values and every signal type that crosses the boundary.

**4. Docs.**
- A new ADR (the next free number: 064 on origin/main, ADR 063 being the app libc): "Signals are stop requests delivered at safe points."
- Addenda to ADRs 016, 059 and 060.
- The SDK and ABI pages, the user-facing shell page for Ctrl-C, CHANGELOG, ROADMAP and CLAUDE.md's ADR count.

## Acceptance criteria

Pytest criteria read tracked inputs from the git index. Commit before running the gates.

**Host and repository gates**

- [ ] **AC1 — Inventory.** After `python3 tools/dbt.py posix`, a pytest in `tools/dbt/tests/test_posix_inventory.py` asserts the following rows.
  - **provided:** `getenv`, `setenv`, `unsetenv`, `raise`, `signal`, `sigemptyset`, `sigfillset`, `sigaddset`, `sigdelset`, `sigismember`, `abort`, `pause` (per Q7).
  - **partial, each with a curated note:**
    - `sigaction` ("handlers run only at safe points, on the app's own task; `sa_flags` other than 0 and `SA_RESETHAND` are refused");
    - `kill` ("reaches the caller's children only; signals 0, `SIGINT`, `SIGTERM`, `SIGKILL`");
    - `sigprocmask`, `sigpending`, `sigsuspend`, `sigwait`, `sigqueue`, `sigtimedwait`, `sigwaitinfo` ("always fails with ENOSYS").
  - **still absent:** `alarm`, `pthread_kill`, `pthread_sigmask`, `sigsetjmp`, `siglongjmp`.

  `python3 tools/dbt.py posix --check` exits 0.
- [ ] **AC2 — Channels.** A pytest asserts:
  - `getenv`, `setenv`, `unsetenv`, `environ`, `signal`, `raise`, `sigaction` and the five set functions are not kernel exports (`dbt.symcheck.exported_names()`);
  - `kill` is reachable through an export or the API table;
  - `libc_pure.yaml`'s header comment no longer lists "no environment" as a criterion.
- [ ] **AC3 — One ABI bump, backward compatible.**
  - `git diff <base>..HEAD -- kernel/duneos_kernel/include/duneos/abi.h` shows exactly one change of `DUNEOS_ABI_VERSION`, a matching `DUNEOS_VERSION_STRING` minor and a new paragraph naming the additions.
  - The `duneos_api_t` offset test introduced by SPEC-posix-03 (`tests/host/test_api_layout.c`) still passes. If it does not exist yet, this spec adds it with the ABI-9 offsets.
- [ ] **AC4 — Layout gate.**
  - `tools/dbt/libc_layout.json` records the values of `SIGINT`, `SIGTERM`, `SIGKILL`, `SIGABRT`, `SIG_DFL`, `SIG_IGN`, `SA_RESETHAND` and `E2BIG`, plus the size and alignment of every signal type in a kernel-facing signature.
  - `test_libc_layout.py` passes and fails on a perturbed value.
- [ ] **AC5 — Environment encoding, host-tested.** `tests/host/test_posix_env.c` (in Makefile `TESTS`) compiles the pure encode/decode used to hand an environment to a child and checks:
  1. a round trip of `{"A=1", "PATH=/bin:/sd/bin", "EMPTY="}` keeps order and values;
  2. an empty environment encodes to an empty block and decodes to `environ[0] == NULL`;
  3. an environment encoding to 513 B is refused with `-E2BIG`, and one of exactly 512 B is accepted;
  4. an entry without `=` is refused with `-EINVAL`;
  5. a truncated block decodes to no entries.
- [ ] **AC6 — Environment functions, host-tested.**
  - A host test links the app-side environment and lock layer with host pthreads and checks:
    - `setenv("X","1",0)` then `setenv("X","2",0)` leaves `"1"`; with overwrite it gives `"2"`;
    - `unsetenv("X")` makes `getenv` return NULL;
    - `setenv("A=B",…)` and `setenv("",…)` return `-1`/`EINVAL`;
    - four threads calling `setenv`/`getenv` 10 000 times each on distinct names end with every name present (the locks are real).
  - A pytest asserts no closure that purelibc selects for these names defines `malloc`/`free` (the OSAL-03 AC8 rule).
- [ ] **AC7 — Signal decision, host-tested.** `tests/host/test_posix_signal.c` compiles the pure disposition and delivery logic and checks:
  1. `sigaction(SIGKILL, …)` and `signal(SIGKILL, h)` fail with EINVAL; signal 0 or > `NSIG` gives EINVAL;
  2. `signal()` and `sigaction()` share one table: after `signal(SIGTERM, h)`, `sigaction(SIGTERM, NULL, &old)` gives `old.sa_handler == h`;
  3. `SA_RESETHAND` resets to `SIG_DFL` after one delivery;
  4. a pending system `SIGTERM` with:
     - `SIG_DFL` → exit;
     - a handler → run the handler, then EINTR;
     - `SIG_IGN` → discard, then EINTR;

     and in all three cases the stop deadline still applies, as given by the existing `duneos_supervisor_stop_decide`;
  5. `SIGKILL` → exit whatever the table holds;
  6. default action codes: 128 + sig, `SIGABRT` 134, `SIGCHLD` ignored;
  7. a handler install during a captured run → EPERM.
- [ ] **AC8 — `kill` argument checks, host-tested.** The same file, or `test_child_wait.c`, drives the child-table logic:
  - `kill(pid, 0)` on a live child returns 0;
  - on a reaped child, a pid of another parent, 0 or a negative pid it returns `-1`/`ESRCH` (Q5);
  - `kill(child, SIGUSR1)` returns `-1`/`EINVAL` (Q6);
  - `kill(child, SIGTERM)` leaves code 143 in the record, `SIGINT` 130 and `SIGKILL` 137.
- [ ] **AC9 — Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `m5stack-cardputer` and `lilygo-t-embed-cc1101`.
  - `python3 tools/dbt.py buildall` passes for both, the two new test apps included.
  - An app calling `alarm()` is refused by `dbt build` with `symcheck` naming `alarm`; checked by a pytest on a fixture.
- [ ] **AC10 — No size regression for apps that adopt nothing.** `python3 tools/dbt.py system size`, measured on the same tree, reports the same block count as the parent commit for every profile under `profiles/`, and passes `boards/<board>/ram_budget.yaml`.
- [ ] **AC11 — Gates and docs.**
  - `python3 tools/dbt.py test` exits 0. The CI floor (`ci.yml:100`) is raised by the tests added.
  - The ADR named in Scope 4 exists, with the 016, 059 and 060 addenda.
  - `docs/dev/posix-conformance.md` is regenerated.
  - `docs/dev/the-sdk.md` documents:
    - the environment and its inheritance and bound;
    - the signal subset, its safe-point delivery and the non-refusable stop deadline;
    - the ENOSYS/absent rule.
  - `docs/dev/abi.md` lists the bump. The user shell page says what Ctrl-C does to a program that catches `SIGINT`.
  - CHANGELOG gets an entry. ROADMAP ticks POSIX-04 and adds the board runs to §6. CLAUDE.md's ADR count goes up by one.
  - `test_wiki_is_product_docs.py` passes.

**Board checks** (CardPuter and T-Embed, kernel from the PR branch, test apps from SD, `usb_shell`)

- [ ] **AC12 — `run test_posix_env`** prints `ok` on every line and ends with `test_posix_env: <N> checks, 0 failed`, exit 0. The checks include:
  1. the app's own `environ[0]` is NULL at start (shell-started, Q3);
  2. it sets `FOO=bar`, spawns itself as a child in `child` mode (`duneos_child_spawn`), and the child reads `getenv("FOO") == "bar"`, sets `FOO=baz` and exits 0;
  3. the parent still reads `bar`;
  4. with 600 B of variables set, the spawn returns `-E2BIG` and no child runs;
  5. 100 `setenv`/`unsetenv` cycles leave `free` within 256 B of its starting value.

  Then `start` of a service and `ps` and `free` look normal.
- [ ] **AC13 — Signal matrix.** The app is `apps/user/test_posix_signals`, one mode per line. Every case leaves the board running, and `klog` shows no assert or panic.

  | Mode | Action | Expected |
  | --- | --- | --- |
  | (a) `term` | `run -b test_posix_signals term` (handler on `SIGTERM`, loop in `select`), then `stop test_posix_signals` | the app writes `caught 15` to `klog` and exits by itself; `klog` shows `stopped at a safe point`, not `forced after` |
  | (b) `int` | foreground, handler on `SIGINT`, loop in `usleep`; press Ctrl-C | it prints `caught 2`, the prompt returns, `echo $?` prints 130 |
  | (c) `ign` | `SIG_IGN` on `SIGTERM`, then `stop` | `klog` shows `forced after` between 1000 and 1600 ms |
  | (d) `none` | no handler, `stop` | exits at a safe point, as before this change |
  | (e) `raise` | `raise(SIGUSR1)` with a handler | the handler ran before `raise` returned; a second run with `SIG_DFL` exits 138 |
  | (f) `abort` | `abort()` | status 134 |
  | (g) `kill` | spawns a child in `term` mode and `kill(child, SIGTERM)` | the child's handler runs and `duneos_child_wait` reports 143; `kill(child + 1000, 0)` returns `-1`/`ESRCH` |
  | (h) `nosys` | `sigprocmask` | returns `-1`/`ENOSYS` |
  | (i) `sleep` | handler on `SIGTERM`, in `sleep(30)`, then `stop` | `sleep` returns a non-zero remainder and the app exits by itself in under 1000 ms |
- [ ] **AC14 — Old apps unchanged.** `test_posix_libc` and `test_pthread`, as built at the parent commit, run on the new kernel and pass. Ctrl-C on a `bin` command (e.g. `cat` with no file) still returns to the prompt with status 130.

## Out of scope

- `getpid`, `posix_spawn`, `waitpid`, `exit`/`_exit`/`atexit` (POSIX-05), and the process-group meanings of `kill(0, …)` and `kill(-pid, …)`.
- An `export` builtin and passing the shell's own variables to children (SCRIPT-01, Q3). A boot environment from `init.yaml` (Q2).
- Asynchronous delivery, signal masks, real-time signals, `SA_SIGINFO`, `alarm` and POSIX timers.
- Stopping or signalling an app's pthreads (ADR 060 Consequences).
- Changing the 1000 ms grace period or the 4000 ms I/O deferral.
- Removing or renaming any export. bspgen-generated files and `sdkconfig.defaults`.

## Risks

- **LEG-37.** The stop path in `supervisor.c` and every safe-point wrapper change, and child spawn gains an environment hand-off. Both boards must be run before merge.
- **A handler that does not exit.** A handler runs app code while a stop is pending. An app that catches `SIGTERM` and keeps running is forced after the grace period, which is the delete path ADR 060 made the exception (held locks, an SD write in flight). Q4 keeps the deadline, and `klog`'s `forced after` makes it visible.
- **Memory.**
  - A child's environment is a copy of up to 512 B from the parent's allocator. A four-stage pipeline holds four copies.
  - Whatever the kernel keeps per slot (the caught-signal bits, the hand-off) adds to `sizeof(app_slot_t)` (560 B, CLAUDE.md "Multi-app"). The free heap on the CardPuter is about 25 KiB with WiFi up.
- **Captured pool.** `setenv` in a captured run draws on the 8 KiB pool (TLSF-02), and the run's strings die with it. No caller may keep `getenv`'s pointer past the run.
- **POSIX expectations.** Code that blocks `SIGINT` with `sigprocmask` gets ENOSYS and may treat it as fatal. Code that expects `SIG_IGN` to survive `stop` will be forced. The ENOSYS rows and the SDK page must say so plainly.
- **Ordering.** `kill` reaches only children until POSIX-05 gives the system a pid namespace. Any rule fixed here for pid 0 and negative pids (Q5) constrains POSIX-05.
- **Threads.** Handlers run only on the app's task. A program whose main task waits in `pthread_join` on a worker that never ends relies on `pthread_join` being a safe point (SPEC-posix-03 Q5).

## Open questions

- Q1 — Where the environment lives and its bound:
  - (a) in the app's memory, handed to a child at spawn, with a 512 B bound (`DUNEOS_EXEC_ARGS_BUF_SIZE`'s size);
  - (b) in the kernel slot;
  - (c) a larger bound.

  Default: (a). It costs kernel RAM only while a spawn is in transit, and a 512 B cap matches the argument block.
- Q2 — The starting environment of init services, `start`, launcher-started apps and restarts:
  - (a) empty;
  - (b) an `env:` map in `init.yaml`;
  - (c) a fixed boot set (`PATH`, `HOME`).

  Default: (a). (b) touches `init.c`, flashimg and the profile schema, and has no caller yet. `TZ` arrives with the time-zone preference (SETTINGS-06).
- Q3 — The shell's part:
  - (a) none here: the shell passes its own `environ`, empty today, to its children, and `export` is SCRIPT-01;
  - (b) add `export` now.

  Default: (a). The shell's variables are a private 12-entry table (`shell_cmds.c:595-627`), and `export` semantics belong with SCRIPT-01's functions and positional parameters.
- Q4 — Can a handler or `SIG_IGN` cancel a system stop?
  - (a) never: the deadline stands;
  - (b) `SIGINT` from Ctrl-C can be cancelled, `SIGTERM` cannot;
  - (c) both can, as in POSIX.

  Default: (a). The supervisor owns the board's liveness (ADR 060), and the console has no second Ctrl-C path to an app that ignores the first.
- Q5 — `kill` targets before `getpid` exists. Default: only live children of the caller, by the pid `duneos_child_spawn` returned. Every other pid, 0 and negatives included, returns `ESRCH`. Revisit in POSIX-05.
- Q6 — The signals `kill` may send. Default: 0, `SIGINT`, `SIGTERM`, `SIGKILL`; others give `EINVAL`. `SIGUSR1`/`SIGUSR2` between apps need a pending set per slot rather than the single stop flag, so they are deferred.
- Q7 — `pause()`. Default: provide it. It is a safe point that returns `-1`/`EINTR` after a caught signal, and it is the natural "wait for `SIGTERM`" primitive for a daemon.
- Q8 — `alarm()`. Default: absent. It cannot report failure, and a timer-driven `SIGALRM` delivered only at safe points would not interrupt a busy loop, which is what `alarm` is used for.
- Q9 — `sa_flags`. Default: accept 0 and `SA_RESETHAND`. `SA_SIGINFO`, `SA_RESTART`, `SA_NODEFER` and others give `-1`/`EINVAL`; silently accepting `SA_RESTART` while calls still return EINTR would be a lie.
- Q10 — The refusal rule (ENOSYS when the function can fail, absent when it cannot). Default: as stated in Scope. It keeps portable code linking without promising behaviour.
- Q11 — Exit codes. Default: 128 + signal number, which keeps today's 130 and 143 and gives 137 for `SIGKILL` and 134 for `abort()`.
- Q12 — Should a stop also end the app's pthreads? Default: no, out of scope (ADR 060). Record it with SPEC-posix-03 Q4 as one follow-up.
- Q13 — Order relative to SPEC-posix-03. Default: the environment part lands first, which unblocks POSIX-03 slice B. The signal part lands after POSIX-03 slice A, so EINTR exists for every safe point that spec adds. Both parts share this spec's single ABI bump: the environment part adds no export, so the bump comes with the signal part.
