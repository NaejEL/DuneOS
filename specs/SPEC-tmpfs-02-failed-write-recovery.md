Status: DELIVERED
Blocking questions: none
Files scope: apps/system/shell_core/**, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/include/duneos/tmpfs_store.h, kernel/duneos_kernel/Kconfig, tests/host/**, .github/workflows/ci.yml, docs/dev/**, docs/user/**, docs/adr/034-shell-pipelines-redirection.md, ROADMAP.md, CHANGELOG.md
Depends on: SPEC-tmpfs-01-chunked-files
Priority: 1

# SPEC — TMPFS-02: a failed pipe or redirect into /tmp never leaves the shell unable to load a command

## Context

Board run 3 (main 525a84e), CardPuter (no PSRAM, about 55.8 KB of internal RAM free after boot):
- `cat /sd/apps/i2cscope.dap | wc -c` (102184 B) printed `shell: write to redirection target failed (/tmp full?)` and then `wc: load failed`. The shell still started the next stage after the write failed (`shell_cmds.c`, the pipeline loop around `s_sink_failed`), while the half-written scratch file (about 45 KB) still held the RAM that `wc` needed to load.
- `cat i2cscope.dap > /tmp/big` failed the same way, but left `/tmp/big` in place. After that, `wc`, `ls`, `rm` and `cat` all failed with `load failed`. Only the builtin `echo x > /tmp/big` (truncate) recovered the shell. `rm` cannot remove the file because `rm` itself cannot load.
- The TMPFS-01 reserve (`CONFIG_DUNEOS_TMPFS_RESERVE_KB`, 8 KiB) only gates tmpfs's own writes. The internal-RAM low-water reached 532 B.

The owner ruled that on no-PSRAM boards a pipe's size is capped by free RAM and the overflow is reported, not removed. Streaming pipelines are future work (ADR 034, threaded model). This spec makes that cap **safe**: hitting it must never leave the shell unable to load a command.

## Scope

1. **Pipeline aborts on a failed write.** When a stage's write to its scratch or redirect target fails, the shell does not start the later stages. It unlinks the pipeline's scratch files before reporting, prints the existing diagnostic once, and the pipeline's status is non-zero.
2. **A failed redirect into /tmp removes the partial target.** For `>` and `>>` whose target is under `/tmp/` and whose write failed, the shell unlinks the target (for `>>`, it truncates back to the size the file had before the command) and says so in one line, e.g. `shell: /tmp/big removed (out of memory)`. Targets outside `/tmp` (SD, `/data`) keep POSIX behaviour: the partial file stays.
3. **The reserve covers a command load.** The default of `CONFIG_DUNEOS_TMPFS_RESERVE_KB` is raised so that after `/tmp` has filled up to the reserve, the largest `/bin` command still loads on the CardPuter. The builder measures this on the host from the built `/bin` `.dap` sizes and the loader's allocation pattern, or takes it from the board-run numbers above. The chosen value is justified in the Kconfig help with that number. The reserve stays a per-board overridable Kconfig.
4. Host tests for the decision logic (abort-on-failure, which targets get unlinked or truncated, `>>` restore size), factored so they compile without ESP-IDF (`tests/host`, `tassert.h`). The suite is added to `tests/host/Makefile` and to ROADMAP's LEG-17 count, and CI `FLOOR` is raised. TMPFS-01 left `test_tmpfs_store` out of `tests/host/.gitignore`; add it.
5. Docs: `docs/user` (shell page) states the no-PSRAM pipe cap and the `/tmp` cleanup; ADR 034 gets a short addendum (cap accepted by the owner, cleanup rule, streaming as future work); ROADMAP records "streaming pipelines" as an open future item.

## Acceptance criteria

1. Host suite green under `make -C tests/host test` for every rule in Scope 1–2.
2. `python3 tools/dbt.py test` green; CI floor raised.
3. `python3 tools/dbt.py flash kernel --build-only` passes for the CardPuter and the T-Embed, with no new warning.
4. `git status` is clean after `make -C tests/host test` (the `.gitignore` entry).

## Board run (post-merge)

- [ ] MANUAL (post-merge) — CardPuter: `cat /sd/apps/i2cscope.dap | wc -c` prints one error, and the next stage is not started. Then `ls`, `cat /board.info`, `wc -c /board.info` and `rm` of any file all load and work without a reboot. `cat i2cscope.dap > /tmp/big` reports the removal, and `ls /tmp` does not list `big`. A 38 KB pipe still passes. The internal-RAM low-water after these steps is reported. T-Embed: the 64 KiB pipe still passes.

## Out of scope

- Streaming (threaded) pipelines.
- Spooling pipes to SD or `/data`.

## Risks

- A larger reserve lowers the biggest pipe that fits on the CardPuter (38 KB passed at 8 KiB reserve). Report the new maximum in the PR.
- LEG-37: the shell's captured path; the board run is required.

## Open questions

- none
