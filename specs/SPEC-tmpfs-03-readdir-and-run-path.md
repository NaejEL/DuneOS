Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/vfs.c, apps/system/shell_core/**, tests/host/**, .github/workflows/ci.yml, tools/dbt/tests/**, docs/dev/**, docs/user/**, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 2

# SPEC — TMPFS-03: `ls /tmp` lists every file, and `run` finds `/bin` commands

## Context

Board run 4 (main 6cf20c9) found two bugs.

1. **`ls /tmp` lists at most one file.** With eight files in `/tmp`, `ls /tmp` showed only `f2`, and `find /tmp` behaves the same way.
   - `tmpfs_opendir` (`vfs_tmp.c`) returns a calloc'd `tmpfs_dir_ctx_t { int scan_idx; }` cast to `DIR *`. ESP-IDF's VFS writes its own `DIR` header (`dd_vfs_idx`, `dd_rsv`) at the start of whatever the driver returns. That overwrites `scan_idx`, and `scan_idx++` then corrupts the VFS index used by the next `readdir`.
   - ESP-IDF's rule is that a driver's directory context must **begin with a `DIR`** member.
   - Check `/dev` (`vfs_dev.c`) and any other in-tree VFS driver with an opendir for the same mistake.
2. **`run` does not look in `/bin`.** `run test_crash` works on the CardPuter only because the SD card holds `/sd/apps/test_crash.dap`. On the T-Embed, whose SD card has no apps, it fails with `cannot open '/test_crash.dap'`, and only `run /bin/test_crash.dap` works. The shell's `run` uses `APPS_DIR "/sd/apps"` (`shell_cmds.c`). The loader's scan order is `/bin`, then `/sd/bin`, then `/sd/apps` (CLAUDE.md "Boot order").

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- Every in-tree VFS directory context starts with a `DIR` member. `tmpfs_readdir` iterates every used inode exactly once, and `telldir`/`seekdir`/`rewinddir`, if implemented, stay consistent.
- `run <name>` without a slash searches `/bin`, then `/sd/bin`, then `/sd/apps`, the loader's order, adding `.dap` when it is missing. With a slash, the path is used as given. The help line and `docs/user` (shell page) say so. If the search order already exists as a shared helper, reuse it rather than writing a second copy.
- Host tests:
  - a tmpfs readdir test with N files that simulates the VFS writing a `DIR` header into the context, written as a host test of the store, or a structural assertion with `offsetof` on the context type;
  - a test of the `run` name-to-path resolution with a fake filesystem.

## Acceptance criteria

1. Host tests green under `make -C tests/host test`; any new suite is added to the Makefile, the LEG-17 count and the CI floor.
2. `python3 tools/dbt.py test` green. `python3 tools/dbt.py flash kernel --build-only` and `python3 tools/dbt.py buildall` pass for the CardPuter and the T-Embed.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — On both boards: create 8 files in `/tmp`, and `ls /tmp` lists all 8 while `find /tmp` matches. On the T-Embed (no SD apps), `run test_crash` finds `/bin/test_crash.dap` and returns to the prompt.

## Out of scope

- Directories inside tmpfs.

## Open questions

- none
