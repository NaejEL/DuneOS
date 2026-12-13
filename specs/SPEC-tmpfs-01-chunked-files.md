Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/include/duneos/**, tests/host/**, .github/workflows/ci.yml, apps/system/bin/cat/**, apps/system/shell_core/**, docs/dev/**, docs/adr/**, ROADMAP.md, CHANGELOG.md
Depends on: none
Priority: 1

# SPEC — TMPFS-01: /tmp files grow in fixed chunks, not one contiguous realloc

## Context

SHELL-02 board run (main 4868b72), criterion (4), "a 64 KiB pipe on both boards", fails on the CardPuter:
- `cat /sd/apps/i2cscope.dap | wc -c` printed 29480 instead of 102184;
- `files.dap` printed 29440 instead of 68976;
- `cat files.dap > /tmp/big` also stopped at 29440 and printed no error.

The T-Embed (PSRAM) passed.

Pipes are serialized through tmpfs (ADR 034, Model A). `tmpfs_write` (`vfs_tmp.c`) grows each file with a single `realloc(inode->data, newcap)`. On the no-PSRAM CardPuter the largest free internal block is about 31 KiB, so a file can never pass that size. The write gets `ENOMEM`, and `cat` ignores the short write. Worse, each realloc briefly needs old plus new size: during the attempt the internal-RAM low-water mark fell to 620 B, and later app loads failed with `load failed` until the file was removed.

## Scope

- Store a tmpfs file as a list of fixed-size chunks (for example 2 KiB; the builder picks the size and justifies it in a comment) instead of one contiguous buffer. Read, write, seek, truncate (`O_TRUNC`), append, unlink and `stat` size keep their current semantics. A write that crosses chunk boundaries is split. Growth never copies existing data.
- On a chunk allocation failure, a write returns the bytes it did write (a short count) or `-1`/`ENOSPC` if none. The file stays consistent and readable up to its new size.
- A floor that keeps tmpfs from draining the internal heap. A write that would take the internal heap's free size below a reserve (Kconfig `CONFIG_DUNEOS_TMPFS_RESERVE_KB`, default chosen and justified by the builder, ≥ 8) fails with `ENOSPC` instead. Read free size through the OSAL allocator API (OSAL-02); no new `heap_caps_*` in `vfs_tmp.c`.
- `bin/cat` checks every `write()` to stdout. On a short or failed write it prints one diagnostic through `duneos_bin_err` and exits non-zero. The shell's redirect path (`>`/`>>`) reports a failed write to its target the same way, if it does not already.
- A host test suite for the chunked store, using the pure logic factored out so it compiles without ESP-IDF (the `tests/host` pattern, `tassert.h`):
  - writes across chunk boundaries;
  - a 100 KiB file written in odd-sized pieces and read back byte-exact;
  - seek and overwrite in the middle;
  - truncate;
  - append;
  - injected allocation failure, giving a short count and a consistent file;
  - the reserve floor.

  The new suite is added to `tests/host/Makefile`, and ROADMAP's LEG-17 suite count is updated.

## Acceptance criteria

1. Host suite green under `make -C tests/host test`, covering every case listed in Scope.
2. `python3 tools/dbt.py test` green; CI `FLOOR` raised by the tests added.
3. `python3 tools/dbt.py flash kernel --build-only` passes for the CardPuter and the T-Embed with no new warning.
4. No `realloc` of a whole file's data remains in `vfs_tmp.c`.
5. ADR 034 (or a short addendum) records that tmpfs storage is chunked, why (no-PSRAM largest free block) and the reserve floor.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — On the CardPuter, a file of at least 65536 B (for example `cat /sd/apps/i2cscope.dap | wc -c`) prints the full size. `cat <file> > /tmp/big; wc -c /tmp/big` matches. The internal-RAM low-water mark stays above the reserve. A following app load succeeds. On the T-Embed the same 64 KiB pipe still passes. A file too large for the free heap makes `cat` print an error and exit non-zero, never succeed silently with a short file.

## Out of scope

- Streaming pipelines (threaded stages, ADR 034 later model).
- Moving tmpfs to PSRAM on PSRAM boards (works today).

## Risks

- Per-chunk overhead on many small files. The builder keeps small files to one chunk and measures the overhead in the PR.
- LEG-37: this is a kernel path every captured pipe crosses, so the board run is required before claiming done.

## Open questions

- none
