Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/fs_perm*.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/fs_perm*.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_loader/src/loader.c, libdune/src/libdune_data.c, sdk/net/known_yaml.c, sdk/net/include/duneos/known_yaml.h, apps/user/settings/settings.c, apps/system/wifi_daemon/wifi_daemon.c, apps/user/test_hardening/duneos.yaml, tests/host/**, CLAUDE.md, specs/SPEC-perm-01-fs-write-enforcement.md, docs/adr/046-*.md, docs/adr/README.md, docs/adr/011-threat-model.md, README.md, ROADMAP.md
Depends on: none
Priority: 2

# SPEC — PERM-01: enforce FS_WRITE on every mutating filesystem call, and add a data-path lookup that creates nothing
## Goal
An app whose manifest does not include `DUNEOS_PERM_FS_WRITE` (bit 6, `abi.h:55`) must not be able to create, delete, rename or open for writing anything on a mounted filesystem. Settings and the read path of wifi_daemon must be able to find `/data/wifi/known.yaml` without creating `/data/wifi`.

## Context
(Code was read in the worktree `settings-01-settings-app`, HEAD `b6fb54c`, which contains origin/main `79ceb89`.)

- **Load-time check.** `resolve_symbol()` (`kernel/duneos_loader/src/loader.c:592-608`) compares `required_perm` with `manifest->permissions`. It only runs for **undefined** symbols that resolve against `s_symbol_table` (`symbols.c:186`). That table gives `unlink`, `rename`, `mkdir` and `rmdir` `FS_WRITE` (`symbols.c:199-200`, `:213-214`), and gives `opendir`/`readdir` `FS_READ` (`:210-211`). `open` is a plain `SYM` with no permission (`:189`, `duneos_open` at `:104`). One symbol covers both read and write opens, so the loader cannot gate opens by mode.
- **The bypass: every libdune app skips the check.** `libdune/src/libdune_fs.c` *defines* `open`/`unlink`/`rename`/`mkdir`/`rmdir` (`:29`, `:71`, `:76`, `:145`, `:150`). Each one dispatches through `__duneos_api_ptr->fs`. The loader injects that table unconditionally (`loader.c:1580-1609`). Because these symbols are defined inside the app, `resolve_symbol` never sees them. The table entries in `kernel/duneos_kernel/src/api.c:224-245` do no permission check: `.unlink = unlink`, `.rename = rename` and `.rmdir = rmdir` are the raw functions, and `api_mkdir` (`:139`) and `api_open` (`:92`) are pass-throughs. picolibc `fopen`/`remove` end up in these same libdune functions. **Result: today no mutating FS call is permission-checked for any app built with libdune (ABI v3), which is every app in `apps/`.**
- **Why runtime, not load-time.** A load-time refusal cannot work: libdune always links these functions, and one `open` symbol serves both read and write. The existing precedent for a runtime refusal is `api_pthread_create` (`api.c:192-200`, ADR 016): it fails at call time with an errno. At the app boundary, the convention is POSIX: return `-1` and set `errno` (`EACCES` here). ADR 001's `int`/-errno convention applies to kernel internals.
- **How an app is identified at runtime.** Spawned apps run in their own task: `slot_by_task()` (`supervisor.c:311`) finds the slot, and through it the loaded app and its manifest (`supervisor.c:892`). Captured apps run inside the **shell's** task. `duneos_loader_captured_active()` (`loader.c:64`) is one **global** flag (`s_captured_jmp`, `:54`), not a per-task one. Threads an app creates with pthreads are not slot tasks.
- **The Settings leak.** The path is `apps/user/settings/settings.c:151` → `known_yaml_store_locate()` (`sdk/net/known_yaml.c:113`) → `duneos_data_path()` (`libdune/src/libdune_data.c:24`), which calls `mkdir("/data/wifi")` at `:46`. Settings' manifest is 288 (FS_READ | INPUT), as `specs/SPEC-settings-01-settings-app.md` AC1 requires. wifi_daemon reads the same file (`wifi_daemon.c:76`) and writes nothing to `/data`. It does write `/tmp/state` and `/tmp/net_status` (`:91-133`) and logs through `sdk/log/dlog.c:43,79`, so it keeps FS_WRITE for those reasons. `iw` and `wifi` write `known.yaml` and keep `known_yaml_store_locate()`.
- **Manifest audit** (permissions in each `apps/**/duneos.yaml` compared with the mutating calls in its sources and in its `$SDK` sources):

  | App | perms | Mutating call | Breaks after this change? | Fix |
  |---|---|---|---|---|
  | `apps/user/settings` | 288 | `mkdir /data/wifi` (through known_yaml) | yes | use the lookup (AC6) |
  | `apps/user/test_hardening` | 0 | `open("/tmp/.hw_state", O_WRONLY\|O_CREAT\|O_TRUNC)` (`test_hardening.c:69`) | yes | add FS_WRITE → 64 |
  | `bin/gpio` (1), `bin/ifconfig` (48), `apps/user/bqinfo` (40), `apps/user/uart_echo` (2) | — | `O_RDWR` on `/dev/*` nodes | no, if `/dev/` is exempt (AC1) | none |
  | All other apps that mutate (cp, mv, rm, mkdir, touch, iw, the shells, logd, the daemons, launcher, wifi, i2cscope, test_data, qemu_*) | include 64 | — | no | none |

## Scope
- A host-testable FS-mutation permission decision.
- Runtime enforcement of that decision in the API table (`api.c`) and in the legacy `duneos_open` (`symbols.c`).
- Correct attribution of the caller's permissions: spawned app, captured app, app-created threads.
- A lookup that creates nothing, in libdune and in known_yaml. Settings and wifi_daemon switch to it.
- The manifest fix from the audit, plus documentation corrections.

## Acceptance criteria
- [ ] AC1 — A pure decision function in a new kernel source file under `kernel/duneos_kernel/src/` (no ESP-IDF or FreeRTOS include) maps (permissions, operation, path(s), open flags) to `0` or `-EACCES`. Rules:
  - `mkdir`, `rmdir` and `unlink` need FS_WRITE.
  - `rename` needs FS_WRITE.
  - `open` needs FS_WRITE when its flags contain any of `O_WRONLY`, `O_RDWR`, `O_CREAT`, `O_TRUNC` or `O_APPEND`.
  - Exception: `open` on a path that starts with the component `/dev/` and has no `..` component is exempt.
  - A read-only `open` never needs FS_WRITE.

  Verified by the new `tests/host/test_fs_perm.c`, which is added to `TESTS` in `tests/host/Makefile` and passes under `make -C tests/host test`. It asserts at least:
  - every operation, with and without FS_WRITE;
  - `/dev/gpiochip0` `O_RDWR` without FS_WRITE → 0;
  - `/tmp/x` `O_WRONLY|O_CREAT` without FS_WRITE → `-EACCES`;
  - `/devx/a` and `/dev/../data/a` opened `O_WRONLY` without FS_WRITE → `-EACCES`;
  - `O_RDONLY` on `/data/a` with permissions 0 → 0.
- [ ] AC2 — In `api.c`, the `s_api.fs` entries `open`, `unlink`, `rename`, `mkdir` and `rmdir` go through wrappers that apply AC1 using the calling app's effective permissions (AC4).
  - On denial, the wrapper returns `-1` with `errno == EACCES`, makes no VFS call, and logs one `klog_w` line that names the app and the operation.
  - Verified by inspection: none of those five fields is initialised with a raw libc function. `idf.py build` passes with no new warning.
- [ ] AC3 — `duneos_open` (`symbols.c:104`), used by legacy apps with ABI ≤ 2, applies the same check. The load-time `SYM_P(..., FS_WRITE)` entries for unlink, rename, mkdir and rmdir stay as they are.
- [ ] AC4 — Effective permissions are attributed as follows:
  - a spawned app's task uses its own manifest;
  - while an app runs captured, **only the task that runs it** uses that captured app's manifest, and the shell's permissions are not added in;
  - other tasks are unaffected by a captured run elsewhere, which fixes the issue that the global `captured_active` flag would otherwise cause;
  - a thread created through `api_pthread_create` uses its creator's manifest;
  - a task with no attribution follows Q1.

  Verified by inspection plus post-merge board check AC10(c).
- [ ] AC5 — `libdune.h` declares, and `libdune/src/libdune_data.c` defines, a non-creating `duneos_data_path_lookup()` with the same arguments, validation and errors as `duneos_data_path()`. Its specific behaviour:
  - It never calls `mkdir`.
  - It returns `0` when `/data/<app>` exists as a directory.
  - It returns `-ENOENT` when that directory is absent, with `out` emptied.
  - It returns `-ENOTDIR` when a non-directory sits in its place.
  - It returns `-ENODEV` when `/data` is not mounted.

  Verified by new cases in `tests/host/test_data_path.c` that assert the `mkdir` stub was called 0 times.
- [ ] AC6 — `known_yaml.h` declares, and `sdk/net/known_yaml.c` defines, a read-side locate (for example `known_yaml_store_lookup()`) built on AC5. Its return code fed into `known_yaml_store_read()` yields the seed `/etc/wifi/known.yaml` alone when the result is `-ENOENT`. Its return code fed into `known_yaml_store_write()` is refused when the result is negative. Verified by new cases in `tests/host/test_known_yaml.c`.
- [ ] AC7 — The sources under `apps/user/settings/` contain no call to `known_yaml_store_locate`, `duneos_data_path` or `mkdir`. `apps/user/settings/duneos.yaml` keeps `permissions: 288`. The existing `test_settings_model` still passes.
- [ ] AC8 — `load_known()` in `apps/system/wifi_daemon/wifi_daemon.c` uses the read-side locate. The `wifi` app and `iw` keep `known_yaml_store_locate()` for writes.
- [ ] AC9 — `apps/user/test_hardening/duneos.yaml` declares FS_WRITE (`permissions: 64`). No other manifest changes, as the audit table shows.
- [ ] AC10 — The following run **post-merge** on the CardPuter (LEG-37; the PO waived pre-merge board runs):
  - (a) Settings shows the known-networks count from `/data/wifi/known.yaml`. With that directory absent, `ls /data` still does not list `wifi` after Settings has run.
  - (b) `mkdir /sd/t`, `touch /sd/t/f`, `mv` and `rm` from usb_shell work.
  - (c) While usb_shell runs a captured bin, a spawned FS_WRITE app can still write.
  - (d) wifi_daemon starts and `/tmp/state/wifi` is updated.
  - (e) Boot reaches the shell with no stack-overflow or watchpoint report.
- [ ] AC11 — `DUNEOS_ABI_VERSION` stays `3` if neither `duneos_api_t` nor `duneos_app_manifest_t` nor `duneos_symbol_t` changes layout. If one does, it becomes `4`, with a history line in the `abi.h` header.
  - The `abi.h:63-66` comment, `CLAUDE.md:116` and `CLAUDE.md:250` must state that FS mutation is also checked at call time; fix every occurrence of the "checked at load time" claim.
  - Gates: `idf.py build` passes with no new warning; `python tools/dbt.py buildall` passes; `make -C tests/host test` passes; `python -m pytest tools/dbt/tests -q` passes.

## Out of scope
- Enforcing FS_READ (`open` read-only, `opendir`) at runtime. `du`/`find`/`cat` and others declare 0 but read through the API table; that is a follow-up (PERM-02).
- Gating device nodes by their own bits (GPIO/I2C/SPI/UART on `/dev/*` opens).
- Net and socket permission bypasses, if any exist.
- bspgen-generated files and frozen phases.
- Any MMU-style isolation: this is a policy guard, not a security boundary.

## Risks
- **Behaviour change without an ABI bump.** Third-party `.dap` files on an SD card that mutate without FS_WRITE will now get `EACCES`. The klog line makes this diagnosable.
- **LEG-37.** The extra wrapper frame and the attribution lookup on the `open` path run inside the shell's task for captured bins, which has a tight stack. AC10(e) checks this.
- **Wrong attribution.** Using the global captured flag, or the shell's permissions for a captured app, would wrongly deny or allow (AC4). Fail-closed on unattributed tasks can break an app that writes from a pthread created outside `api_pthread_create`.
- **Exemption bypass.** A path-prefix exemption can be fooled by lookalike prefixes or `..` components (covered by AC1 cases). Relative paths and a cwd are not handled if the VFS supports them; see Q3.
- **Lock order.** The attribution lookup must not take `s_lock` in a context that already holds it.

## Open questions
- Q1 — Should a task with no attribution that calls through the API table (for example a thread created via the legacy `pthread_create` symbol) be denied mutation (fail closed) or allowed (fail open)?
  Default: deny with `EACCES` plus a `klog_w`. A permission guard should fail closed, and every in-tree thread creation goes through `api_pthread_create`, which gets attribution under AC4.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Should `/tmp` be exempt from FS_WRITE, since it is volatile and used for IPC state under ADR 027?
  Default: no exemption. `unlink`/`mkdir` are already gated with no `/tmp` exception (`symbols.c:199,213`). Only `test_hardening` needs a manifest change, and wifi_daemon keeps FS_WRITE anyway for dlog.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should relative paths be resolved against a cwd before the `/dev/` exemption is applied?
  Default: treat any path that does not start with `/` as non-exempt, which is the conservative choice.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should this get an ADR (046)? It changes the "permissions are load-time only" design that `abi.h` and `CLAUDE.md` describe.
  Default: yes, a short ADR recording the choice of runtime over load-time and the attribution rules.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should a pytest or host check scan `apps/**` for mutating calls in manifests that lack FS_WRITE, so the audit does not drift?
  Default: no. Such a scan is heuristic and its false positives are hard to make objective; the AC1 runtime check plus the klog line catches regressions.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).

