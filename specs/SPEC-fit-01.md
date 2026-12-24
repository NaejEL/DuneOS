# SPEC — FIT-01: the second train fits the CardPuter and the M5Stack Core again

Status: APPROVED
Blocking questions: none
Files scope: tools/dbt/relocprune.py, tools/dbt/builder.py, tools/dbt/constants.py, tools/dbt/tests/**, tools/iconproto/icon_svg.c, apps/system/shell_core/**, apps/system/usb_shell/**, apps/system/uart_shell/**, apps/system/jtag_shell/**, apps/system/telnetd/**, apps/user/g_shell/**, apps/system/wpa_supplicant/**, tests/host/**, tests/board/fit-01.yaml, docs/adr/022-app-elf-section-optimization.md, docs/adr/083-linux-userland-names-and-formats.md, docs/dev/architecture.md, docs/dev/reference/wpa-supplicant.md, docs/dev/dbt/**, docs/user/**, .github/workflows/ci.yml, CLAUDE.md, CHANGELOG.md, ROADMAP.md, project/roadmap/**, specs/SPEC-fit-01.md
Depends on: `train/2-services-shell` at 9a862ef1
Delivered when: the verifier approves AC1 to AC12, AND the orchestrator has run AC13 to AC16 before merge (LEG-37: every app image changes).

## Context

Measured on 9a862ef1 with `dbt system size`:

| Check | Today | Target |
| --- | --- | --- |
| cardputer-full, free blocks (margin 26) | 24, fails | at least 32 |
| Launcher + iconcache (S2a), exec pool, full and release | short 6872 B | short 5428 B or less |
| cardputer-net, WiFi + `ntpd -q`, exec pool | short 588 B | 512 B spare |
| M5 Core profiles, WiFi + `ntpd -q`, internal RAM | short 398 B | 512 B spare |

### Where the bytes are

**Flash.** `usb_shell.dap` is 68 KB on flash for 27 KB of code and constants. Its relocation table is 37,896 B.
- Most entries are `R_XTENSA_SLOT0_OP`: a load, call or branch to a target in the same section.
- `ld -r` has already written the right offset. The section is loaded in one piece, so the offset never changes, and the loader rewrites the same bytes.
- `relocprune.py` already drops two other kinds of useless entry.

**Exec pool.** `usb_shell` and `telnetd` each carry a full copy of `shell_core`, so a shell saving counts twice on cardputer-net.

**Internal RAM.**
- Each resident shell keeps 2 KB of Tab-completion names, 2.5 KB of variables and 1.3 KB of help text, used or not.
- `wpa_supplicant` has an 11184 B stack because `answer()` builds a 2802 B reply on it.
- On the M5 Core its code also counts as internal RAM. Its code plus the 4096 B kept for later commands must stay within 12288 B, so the daemon has a limit of **8192 B of code**.

### Reductions, ranked

"Measured" means compiled from a copy of the sources. The rest is estimated. The Builder measures again on real builds.

| # | Reduction | Gain | How obtained | Risk | Effort | Verdict |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Drop relocation entries that change nothing | cardputer-full 195 to 123 blocks of `.dap`; release 194 to 123; net 168 to 108; M5 default 270 to 171 | file sizes measured, blocks computed | low: proved per entry at build time | small | **do** |
| 2 | Five compiler flags (Scope 2) | code: usb_shell -852, telnetd -880, iconcache -444, settings -416, launcher -192, ntpd -108, bala -888; 61 CardPuter apps -4849 B; `wpa_supplicant` +24 to +32 | measured | medium: loops may run slower | very small | **do** |
| 3 | Shell variables allocated when first used | data -2588 B per shell, code +40 | measured | low | small | **do** |
| 4 | Completion table allocated for the Tab press only | data -2076 B per shell, code +44 | measured | low | small | **do** |
| 5 | `wpa_supplicant` reply buffer allocated per request | stack 11184 to 8192 B (-2992) | computed with dbt's stack formula | low | small | **do** |
| 6 | `help` text read from a file | data -1288 B per shell, code +20 | measured | low | small | **do** |
| 7 | Keep three functions of `icon_svg.c` and the shell's `read_line` out of line | iconcache -272 B, each shell about -100 B | measured | none | very small | **do** |
| 8 | Launcher logs to the kernel ring only | code -752, data -292 | measured | loses the launcher's log file and its frame times | small | no: not needed, and AC14 reads that file |
| 9 | One table of built-in names, one pipeline splitter, one "out of memory" helper | code about 0 to -16, data -56 | measured | low | small | no |
| 10 | Move `start-stop-daemon` to the SD card | 2 blocks | build log | without a card, nothing can be started that outlives its shell | small | no |
| 11 | Fold `wpa_migrate` into the daemon | 4 blocks (2 after #1) | code read | adds about 1.5 KB to a resident image and breaks the 8192 B limit | medium | no: it also writes the file for `SAVE_CONFIG`, so without it no WiFi password could be saved |

Expected result with 1 to 7 (estimates):

| Check | Expected |
| --- | --- |
| cardputer-full | about 97 blocks free |
| S2a | short by about 5020 B |
| cardputer-net, `ntpd -q` | about 1180 B spare |
| M5 Core, `ntpd -q` | about 8390 B spare |

## Scope

1. **Relocation entries.** On Xtensa, `dbt build` drops a `SLOT0_OP` entry only when both are true: its target is in the section it patches, and applying it leaves the instruction bytes unchanged. Any other entry stays. RISC-V images are unchanged. The loader is not touched, and older `.dap` files still load.
2. **Compiler flags.** Xtensa apps and libdune also compile with `-fno-cse-follow-jumps -fno-move-loop-invariants -fno-tree-tail-merge -fno-tree-dominator-opts -fno-tree-loop-im`.
3. **Resident shells.**
   - The completion table exists only while a Tab press is handled. With no memory, Tab completes nothing and the shell goes on.
   - The variable table is taken when the first variable is set and freed when the last is unset. With no memory, the assignment prints `shell: out of memory` and `$?` is 1.
   - The `help` text ships as a data file in every image that has a resident shell, through the existing `data:` mechanism. If the file is missing, `help` prints the built-in names and returns 0.
4. **`iconcache` and `read_line`.** Reduction 7. Icons stay identical, pixel for pixel.
5. **`wpa_supplicant` memory.** The reply buffer is allocated for one request, wiped and freed. With no memory the client gets `FAIL`.
6. **`-B` is refused by name.** Today it is accepted and ignored, which breaks rule 1 of ADR 083.
   - Message: `wpa_supplicant: -B is not supported, use 'wpa_supplicant &'`, status 1, before any file or radio access.
   - The usage line loses `[-B]`. The reference page also names `start-stop-daemon` for a telnet session, whose jobs end with it.
   - ADR 083 records why: DuneOS has no `fork` and no way for a running program to leave its parent.
7. **A second `wpa_supplicant` refuses to run.**
   - If another live program of that name exists, it prints `wpa_supplicant: already running` on fd 2 and in `/dev/kmsg`, and exits 1 before writing any state file or using the radio.
   - This is what MULTI-RUN-01 (Scope 6) asks of daemons. That spec later adds ` (pid N)`, handles two copies started at the same instant, and covers the other daemons. Tests here match the start of the message, so they stay valid.
   - The shell itself does not refuse: two instances of a program remain allowed.
8. **Docs.** ADR 022 addendum with the before and after figures and the rejected rows; `architecture.md` and the relocation line of `CLAUDE.md`; the `wpa_supplicant` page; CHANGELOG; ROADMAP. The ROADMAP gets one row for a real `-B` (Q1).

**Overlaps with work in progress**

| Cycle | Common files | Rule |
| --- | --- | --- |
| LINUX-05A | `shell_core` (`exit`, `help` text), docs, `ci.yml` | FIT-01 does not touch `cmd_exit` or the built-in list. It moves the help text without rewriting it. The second to merge carries LINUX-05A's wording into the file. |
| BENCH-FIX-01 | none in `settings`; `ci.yml`, CHANGELOG | Settings shrinks by the flags alone. Do not edit it. |
| STOP-FORCE-01 | none in the supervisor; `ci.yml`, CHANGELOG | No kernel file changes here. |
| MULTI-RUN-01 | `shell_core`, `wpa_supplicant` | It starts after this one. |

**Builder rules**
- Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git commit --amend`. Never commit or restore `dependencies.lock`. Run with `--no-ship`.
- Commit before running tests that read the git index. No build under `/tmp`. No serial port.
- Measure after each reduction, in the order of the table.

## Acceptance criteria

Sizes come from `python3 tools/dbt.py system size --profile <p>` after a clean `system build`.

- [ ] AC1 — **Only useless entries are dropped.** `test_relocprune.py` covers a load, a call, a jump and each branch form. A resolved entry is dropped. An entry with a wrong offset, and one whose target is in another section, are kept. A RISC-V image is unchanged. A second pass changes nothing.
- [ ] AC2 — **The loader agrees.** A test runs the loader's own `reloc_slot0.c` on each dropped form at two load addresses: 0 bytes change. The Builder applies the same check to every app of cardputer-full and m5stack-core-default and records the entry count and 0 changed bytes in ADR 022.
- [ ] AC3 — **Flash.** cardputer-full has at least 80 blocks free (margin 26 unchanged), cardputer-release at least 80. `usb_shell.dap` is at most 36 KB. No profile has fewer free blocks than on 9a862ef1.
- [ ] AC4 — **S2a.** On cardputer-full and cardputer-release the exec pool is short by at most 5428 B.
- [ ] AC5 — **`ntpd -q` fits.** Spare is at least 512 B of exec pool on cardputer-net, and at least 4096 B of internal RAM on m5stack-core-default, -led and -netram.
- [ ] AC6 — **No budget is bent.** `git diff 9a862ef1 -- boards/*/ram_budget.yaml profiles tools/dbt/rambudget.py` is empty. `system size` returns 0 for every profile listed in `_tmp/merge2/summary.txt`.
- [ ] AC7 — **Per app.** Against 9a862ef1:
  - `usb_shell` and `uart_shell`: code at least 700 B smaller, `.data` + `.bss` at least 4600 B smaller, `.rodata` at least 1200 B smaller;
  - `telnetd`: code at least 700 B smaller;
  - `iconcache`: code at least 600 B smaller;
  - `wpa_supplicant`: stack at most 8192 B, and code at most 8192 B on the M5 Core;
  - every app not edited here: code grows by at most 32 B.
- [ ] AC8 — **Flags.** `test_xtensa_size_flags.py` asserts the 8 size flags on Xtensa and none on RISC-V.
- [ ] AC9 — **Shell.** Host tests in the no-PSRAM and PSRAM builds:
  - after Tab, and after unsetting the last variable, nothing allocated for them remains;
  - with a failing `malloc`, Tab changes nothing, and `x=1` prints the error and gives status 1;
  - 12 variables still work;
  - `help` prints the file; without it, it prints the built-in names and returns 0.
  - The existing shell suites pass; only the `help` expectations may change.
- [ ] AC10 — **`wpa_supplicant`.** Host tests:
  - `-B`, alone or with `-i` and `-c`, gives the exact message and status 1, and opens no state file;
  - with one other live instance it prints `wpa_supplicant: already running` and exits 1 before its first write; with none, or only a stopped record of that name, it starts;
  - with a failing `malloc` a request answers `FAIL`;
  - the buffer is wiped before it is freed.
- [ ] AC11 — **Icons.** The icon renderer's host suites pass with no reference image changed.
- [ ] AC12 — **Gates.** `python3 tools/dbt.py test` and `buildall` pass. `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for the CardPuter, T-Embed, M5 Core and Guition. `git diff 9a862ef1 -- kernel arch lib/elf` is empty. The CI pytest floor rises by the number of tests added.
- [ ] AC13 — **Board, new script** `tests/board/fit-01.yaml` on the CardPuter and M5 Core:
  - `help` shows its text; a variable is set, read and unset;
  - `wpa_supplicant -B` gives status 1;
  - with the daemon running, `wpa_supplicant` gives the message and status 1, and `wpa_cli status` still answers;
  - `stop wpa_supplicant`, then `wpa_supplicant &`, starts within 3 s.
- [ ] AC14 — **Board, speed.** On the CardPuter and T-Embed, with a card, five launcher starts before and after: the median first-frame time in `/sd/var/log/launcher.log` is at most 5% higher. The median time of ten `ls /bin` is not higher.
- [ ] AC15 — **Board, clock and memory.** On cardputer-net and m5stack-core-default with WiFi up, `ntpd -q` returns 0. At rest, `MemFreeBytes` is at least 4000 B higher than on the parent on the M5 Core.
- [ ] AC16 — **Board, replay.** Three cold boots per board with no stack, panic or watchdog record. These scripts pass:
  - all boards: `smoke.yaml` three times, `shell-run-01.yaml`, `linux-01-shell.yaml`, `linux-02-commands.yaml`, `linux-03-daemons.yaml`;
  - CardPuter: `ram05_flash_load.yaml`, `ram05_heap_map.yaml`, `net_ram_baseline.yaml`, `net_ram_down.yaml`, `wdt-ls-01-cardputer.yaml`;
  - M5 Core: `net_ram_m5.yaml`, `bala-headless.yaml`, `bala-remote-headless.yaml`;
  - T-Embed: `linux-01-shell-sh.yaml`, `net_svc_ac32_tembed.yaml`, `posix-suite.yaml`;
  - Guition, when it is on the bench: `smoke.yaml`.

## Out of scope

- The kernel, the loader, the ABI, `ram_budget.yaml`, profile contents, new manifest fields.
- Removing a service or a command, raising a margin, shared SDK code, running code from flash.
- `settings`, `gpio`, `i2c`, `battery`, `cmd_exit`, the supervisor.
- A second-instance check for the other daemons, the pid in the message, two copies started at the same instant: MULTI-RUN-01.
- Bringing SD programs back to flash with the space gained: an owner choice, later.
- Dropping RISC-V relocation entries: not measured.

## Risks

- **Every app image changes.** A wrongly dropped entry would crash an app. AC1, AC2 and the three boots cover it.
- **Slower loops.** Two of the flags stop the compiler moving work out of loops. Drawing, icon rendering and `bala` are the places to watch (AC14, AC16). If AC14 fails, remove `-fno-tree-loop-im` first, then `-fno-move-loop-invariants`, and measure AC4 and AC5 again.
- **S2a has about 400 B to spare** under its limit, by estimate. If it misses, reduction 8 is the next step and needs the owner's agreement.
- **`wpa_supplicant` is close to its 8192 B limit:** the trial build with changes 5 and 7 was 8057 B.
- **Memory taken on demand can fail.** A variable set while WiFi is up needs 2.5 KB of free heap. The shell says so and goes on.
- **Stop, then start at once.** A stopping daemon still counts for up to 1 s, so the new one may refuse, as MULTI-RUN-01 also notes. A service with `restart: always` started beside a manual copy refuses until its circuit breaker stops it.
- **Shell stacks are fixed by hand.** The flags alone made no `usb_shell` stack frame larger. The Builder repeats the check on the final code.

## Open questions

- Q1 — `-B` is the usual way to start `wpa_supplicant` on Linux. What do we do?
  - (a) Refuse it by name now and plan a real detach.
  - (b) The program starts a second copy of itself without `-B` and exits. Both images are loaded for a moment, which does not fit the M5 Core's overflow memory, and it adds code to a resident daemon.
  - (c) Add a kernel call like `daemon(3)`. This is the right long-term answer and would also serve `hostapd -B`, but it changes the ABI and the supervisor, which STOP-FORCE-01 is editing.
  Default: (a), with a ROADMAP row for (c).
- Q2 — Keep `start-stop-daemon` in the flash of cardputer-full?
  Default: yes. It costs 2 blocks and about 97 would be free. On the card only, a board without a card could not start a program that outlives its shell.
- Q3 — Move the help text now, while LINUX-05A edits it?
  Default: yes, as the last commit, so it can be redone alone in a conflict. The four targets hold without it.

## Orchestrator notes

- Every question keeps its default. Deliver the reductions in the order of the table, one commit each, the help text last.
- Safety first for reduction 1: an entry is dropped only on proof (AC1, AC2), never by type alone. Record also the load time or the number of entries read per app, before and after, where a host test or the build can tell.
- Measure static RAM per resident shell as well as code: the owner ranks RAM before flash.
- **Shared build queue.** Several cycles work on this PC (8 threads, 15 GB). Kernel builds, `dbt test`, `buildall`, `system build` and full host-suite runs wait by themselves for one of two slots, then run on 4 threads at low priority; type them as usual (`python3 tools/dbt.py test`). Waiting several minutes is normal, so use a long timeout or the background, one heavy job at a time per cycle, and none for a check a single test file can answer.
- `TMPDIR` is set to a folder on the disk; never write to `/tmp`, no worktree or build there.
- **No board**: never flash, never open a serial or MTP port, never call esptool. Board criteria become rows of `project/roadmap/board-runs-pending.md`, run later by the orchestrator; the Verifier judges the rest, and that the board scripts exist.
- Tests read the git index: commit, then run the gates. Restore a file with `git show <rev>:<path> > <path>`; `git checkout -- <path>`, `git restore`, `git reset` and `git stash` stop the cycle. Leave no background test run behind.
- `docs/` is product documentation in English: no ticket ID, phase or board run in it. The repository is public: no SSID, password or real MAC address anywhere.

## If this cycle starts again

It may be cut by a time limit; its work is then in the tree. When `.harness/runs/` already holds `builder-*.md` or `verifier-*.md` at the start, read them first and close every finding still open instead of starting over.
