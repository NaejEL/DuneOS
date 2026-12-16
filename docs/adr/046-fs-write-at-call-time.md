# ADR 046 — FS_WRITE is checked at call time, against the calling app's own manifest

**Status:** Accepted · 2026-12-10

## Context

Permissions were a load-time check only: `resolve_symbol()` in the loader
compares a symbol's `required_perm` with the manifest while relocating an
undefined symbol. `abi.h` and `CLAUDE.md` described the design that way.

That check never ran for a filesystem mutation in any app built against
libdune (ABI v3), which is every app in `apps/`. libdune *defines* `open`,
`unlink`, `rename`, `mkdir` and `rmdir` inside the app and dispatches them
through the `duneos_api_t` table the loader injects unconditionally, so the
loader has nothing to resolve. The table entries were the raw libc functions.
Separately, one `open` symbol serves reads and writes, so even the legacy
per-symbol path (ABI ≤ 2) could not gate a write-mode open.

Settings (permissions 288, no FS_WRITE) created `/data/wifi` on its first run
through `duneos_data_path()` — the leak that surfaced it.

## Decision

**FS_WRITE is enforced at call time, in the kernel, on every mutating
filesystem entry point an app can reach.** The load-time `SYM_P(...,
FS_WRITE)` entries stay: they are still what an ABI ≤ 2 app meets first.

1. **One pure decision.** `duneos_fs_perm_check()` (`kernel/duneos_kernel/
   src/fs_perm.c`, host-tested by `tests/host/test_fs_perm.c`) maps
   (permissions, operation, path, open flags) to `0` or `-EACCES`. `unlink`,
   `rename`, `mkdir`, `rmdir` need FS_WRITE; `open` needs it when its flags
   hold any of `O_WRONLY`, `O_RDWR`, `O_CREAT`, `O_TRUNC`, `O_APPEND`. A read-only
   open never does.
2. **`/dev/` is exempt for open only.** A path that begins with the `/dev/`
   component and has no `..` component is a device node, gated (or not yet)
   by its own bits — GPIO, I2C, UART — not by FS_WRITE. Lookalike prefixes
   (`/devx/`), `..` escapes and relative paths are never exempt; there is no
   cwd to resolve them against.
3. **No `/tmp` exemption.** `/tmp` is volatile but it is the ambient-state
   bus of [ADR 027](027-ambient-system-state.md); writing it is a write.
4. **The app boundary speaks POSIX.** A refused call returns `-1` with
   `errno = EACCES`, makes no VFS call, and logs one `klog_w` line naming the
   app and the operation. [ADR 001](001-error-model.md)'s `int`/-errno is the
   convention *inside* the kernel (`duneos_supervisor_fs_permit()` returns
   `-EACCES`); the wrappers translate. This follows the runtime-refusal
   precedent of `api_pthread_create` ([ADR 016](016-captured-app-exit.md)).
5. **Attribution is per task, never global.** The effective permissions of
   the calling task are, in order:
   - the captured app's manifest, **on the task that runs it only** — the
     loader brackets the app body with `captured_enter`/`captured_leave`, and
     the host shell's own permissions are not added in. The global
     `captured_active` flag is not used: another task's captured run must not
     change what this task may do;
   - the task's supervisor slot manifest (a spawned app);
   - for a thread created through the API table's `pthread_create`, its
     creator's permissions, carried in a pthread key so they die with the
     thread;
   - otherwise none — **fail closed**. An unattributed task may still read.

   Exception: an app calling `loader_run` through the API table runs the
   loaded app inline, unbracketed, under the caller's permissions. Left as is:
   no in-tree app calls it (the supervisor's call runs on the slot's own
   task, attributed by its slot), and bracketing it would need
   `run_captured`'s lock and exit semantics — callers use that instead.
6. **Readers need a lookup that creates nothing.** `duneos_data_path()`
   creates `/data/<app>`, so it is a write. `duneos_data_path_lookup()` and
   `known_yaml_store_lookup()` give the read side the same path without it;
   Settings and wifi_daemon's `load_known()` use them.

## Consequences

- A `.dap` that mutates without declaring FS_WRITE now gets `EACCES` where it
  used to succeed. No ABI bump: no struct layout or calling convention
  changed, and the `klog_w` line names the app. In-tree, only `test_hardening`
  needed its manifest corrected.
- The check runs on the `open` path of a bin (since SHELL-SPAWN-01 on its own task's stack, before it on the shell's)
  (LEG-37). The allowed path adds no formatting frame: the `klog_w` is in an
  out-of-line cold function, and a read-only open is decided before the
  attribution lookup runs.
- This is a policy guard, not a security boundary: [ADR 011](011-threat-model.md)
  stands, and its second line of defence ("checked at load time") is now
  partly a call-time check. Confused deputy: a read-only app can launch or
  run-captured an FS_WRITE `/bin` app, which writes with its own manifest;
  [ADR 047](047-fs-read-and-device-bits-at-call-time.md) §7 decides to keep it so.
- FS_READ and the device-node bits are checked at call time too since
  [ADR 047](047-fs-read-and-device-bits-at-call-time.md), which withdraws
  §5's "an unattributed task may still read" and replaces §2's blanket `/dev/`
  exemption with a per-node table.
