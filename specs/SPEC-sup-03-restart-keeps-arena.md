Status: PROPOSED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/captured_pool.c, kernel/duneos_kernel/include/duneos/**, kernel/duneos_loader/**, kernel/duneos_kernel/Kconfig, tests/host/**, .github/workflows/ci.yml, tools/dbt/tests/**, docs/dev/**, docs/adr/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md
Depends on: none
Priority: 1

# SPEC — SUP-03: a restarted service lands back in the app arena, not in the kernel heap

## Context

Board run 4 (main 6cf20c9), on the CardPuter (no PSRAM):
- After the first `exit` of `usb_shell`, which has `restart: always`, every pipe fails with `/tmp full?` until reboot.
- Free internal RAM after the restart is 33204 B, against about 55.8 KB at boot. That leaves only 436 B above TMPFS-02's 32 KiB `/tmp` reserve.
- Board run 3 showed the same drop (35376 B) with the old 8 KiB reserve.
- Over the restart, the app arena goes from 6412 B free to 26896 B free (largest block 20480 B), and the "services" share of the kernel heap grows by about 20.4 KB.

So after a restart, something the shell used to get from the arena is now served by the kernel heap, through the silent fallback in `duneos_supervisor_arena_alloc()` (`supervisor.c`, "arena full → degrade to general heap"). The likely candidates are its 20 KiB task stack and its loader image. The restart path (`supervisor.c`, the `should_restart` block after `slot_heap_free` and the stack free) frees the old slot's memory, then relaunches.

The suspected cause is allocation order or alignment. At boot, the shell's stack is allocated into a pristine arena. On relaunch, the new image's sections or the captured-pool/heap-pool allocations take part of the freed span first. The remaining 20480 B block is then just too small for a 20 KiB stack plus alignment or header, so the stack falls back to the kernel heap. The builder confirms the cause with measurements before fixing.

Earlier, a second, unexplained loss of about 2.1 KB appeared after a series of SD app runs (`test_pthread`, `test_hardening`, `test_crash`, …). Investigate it in the same pass. If its cause is different, record it in ROADMAP as its own item rather than fixing it blind.

## Tooling note for the builder (headless run)

Create and edit files with the Write and Edit tools only. The headless allow list denies shell heredocs (`cat > f <<EOF`), `mkdir`, `find` and compound shell commands. Write creates missing directories. Search with Glob/Grep. Build and test only through `python3 tools/dbt.py …` and `make -C tests/host …`.

## Scope

- Find exactly which restart-path allocation leaves the arena. Log each launch-time allocation's size and whether it landed in the arena or the kernel heap, behind a debug Kconfig or a `klog_d`, and capture it once on the board.
- Fix it so that a service restarted N times keeps the same arena/heap split as at boot. Options to weigh:
  - allocate the stack before the image on every launch, so the largest block goes to the largest request;
  - give each restartable slot a reserved arena span;
  - make the arena allocator avoid splitting the block a pending stack needs.

  Choose the smallest change that holds over repeated restarts and justify it in a comment.
- The silent fallback stays, so a full arena never hard-fails. But each fallback of an allocation ≥ 4 KiB logs one `klog_w` with the size, so the next case names itself.
- A host test of the decision, if the arena logic can be compiled on the host with a fake `multi_heap` (the `tests/host` pattern). Otherwise a test of the ordering function that is factored out. The test simulates boot, then exit, then relaunch, 10 times, and asserts the stack-sized block stays in the arena.

## Acceptance criteria

1. Host test green under `make -C tests/host test`. The suite is added to `tests/host/Makefile`, ROADMAP's LEG-17 count is updated, and the CI floor is raised by the tests added.
2. `python3 tools/dbt.py test` green; `python3 tools/dbt.py flash kernel --build-only` passes for the CardPuter and the T-Embed with no new warning.
3. CLAUDE.md "Hard-Won Lessons" gets one line if the cause is a general allocation-order trap.

## Board run (post-merge)

- [ ] MANUAL (post-merge) — CardPuter: record the internal free RAM at boot, then `exit` the shell 5 times. After each restart the free RAM stays within 1 KB of the boot value, the arena's free size returns to its post-boot value, and `ls | wc -c` and a 16 KB pipe pass after every restart. klog shows no fallback warning. T-Embed: the same with 3 exits.

## Out of scope

- Changing the TMPFS-02 reserve or the pipe cap.

## Risks

- LEG-37: launch ordering and stack placement. The board run is required.

## Open questions

- none
