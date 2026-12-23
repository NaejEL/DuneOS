# SPEC — LINUX-01: shell built-ins and conventions follow POSIX sh and BusyBox

Status: APPROVED (owner 2026-12-22)
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/bin_args.h, apps/system/shell_core/**, apps/system/bin/sh/**, tests/host/**, .github/workflows/ci.yml, kernel/duneos_kernel/include/duneos/stdout_relay.h, kernel/duneos_kernel/src/stdout_relay.c, kernel/duneos_kernel/src/supervisor.c, tests/host/test_stdout_relay.c, tests/board/linux-01-shell*.yaml, libdune/include/duneos/shellpipe.h, kernel/duneos_kernel/include/duneos/shellpipe.h, docs/dev/abi.md, apps/system/shell_core/**, apps/system/bin/**, apps/system/usb_shell/**, apps/system/uart_shell/**, apps/system/jtag_shell/**, apps/system/telnet_shell/**, apps/user/g_shell/**, kernel/duneos_kernel/include/duneos/bin_args.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/drivers/drv_shellpipe.c, kernel/duneos_loader/src/captured_stdout.c, kernel/duneos_loader/src/loader.c, libdune/src/libdune_env.c, tests/host/**, tools/dbt/tests/**, tests/board/linux-01-shell.yaml, docs/user/**, docs/dev/posix-conformance.md, docs/adr/033-cli-coreutils-conventions.md, docs/adr/034-shell-pipelines-redirection.md, docs/adr/083-linux-userland-names-and-formats.md, ROADMAP.md, CHANGELOG.md, .github/workflows/ci.yml
Depends on: ADR 083 merged (it is, e03ad620). None of LINUX-02/03/04; they depend on this one (exit codes, stderr, the compatibility-name hook in Scope 9).
Delivered when: the verifier approves AND the orchestrator has run `tests/board/linux-01-shell.yaml` green on the CardPuter (USB 3-2, no-PSRAM resident shell), the T-Embed (USB 3-4, line runner + /bin/sh), the M5Stack Core (CP2104) and the Guition (USB-JTAG 3-1), plus 3 cold boots per board with no stack-overflow or watchdog record (LEG-37: the resident shells' code and stack depth change).
Verified: factory-run-20261223-064743

## Context

ADR 083 §1 says a command keeps the Linux/BusyBox meaning of every flag it accepts and refuses the rest. The shell and the bins' common conventions break this today. Re-verified on origin/main e03ad620:

- **`echo`.** `cmd_echo` (apps/system/shell_core/shell_cmds.c:213-226) copies every argv word verbatim, so `echo -n x` prints `-n x`.
- **Redirections.** `parse_redirs` (shell_cmds.c:1625-1666) knows only `<`, `>` and `>>`. In `cmd 2>f`, the `2` stays in the command text as an argument and stdout goes to `f`. `2>&1` creates a file named `&1`.
- **Diagnostics go to fd 1.** `duneos_bin_err` and `duneos_bin_badopt` (kernel/duneos_kernel/include/duneos/bin_args.h:190-209) write to `STDOUT_FILENO`. ADR 033 §3 called this temporary, and ADR 034 "stderr" reserved fd 2. Since ADR 062 §1 the fd table is global to every task, and the loader binds fd 1 to the shared `/dev/shellpipe` (kernel/duneos_loader/src/captured_stdout.c:8-20). A per-child fd 2 is therefore kernel routing work, not a bin-only change.
- **Exit codes.** `grep` returns from `app_main` (exit 0) on a bad option, a missing pattern, a bad pattern, a missing file and no match (apps/system/bin/grep/grep.c:96-131). `ping` always exits 0 (ping.c). `cat` exits 0 after `cat: X: No such file` (cat.c:49-53). `mkdir`, `mv`, `rm`, `wc`, `head`, `find` and `sed` never call `duneos_exit`; `du` and `df` return 0 after `badopt`. `start`, `stop` and `restart` exit 0 on usage errors and launch failures (start.c:31-43). ADR 033 §4 promised non-zero "once exit codes are surfaced"; ADR 059 surfaced them (`$?`).
- **Arguments never read.** `ps`, `free`, `klog`, `battery`, `input` and `services` never read argv, so every flag is silently ignored.
- **`test` / `[`.** `cmd_test` (shell_cmds.c:1402-1440) returns 1 on an unknown operator, an unknown unary flag or a wrong operand count. Audit correction: `[` without `]` already returns 2 (:1405). There is no `!`, `-s`, `-r`, `-w`, `-x`.
- **`exit N`.** In the PSRAM line runner (`SHELL_THIN`), `cmd_exit` (shell_cmds.c:~1576-1581) ignores N. In the no-PSRAM resident shell (`SHELL_FULL`/`SHELL_OLD`), `exit N` at top level calls `duneos_exit(0)` (:1540-1545) and honours N only inside a script. The audit's "#41" understated the second case.
- **`$PATH` / `$HOME`.** The search order `/bin` then `/sd/bin` is hardcoded (`bin_path`, shell_cmds.c:322-330; `BIN_DIR`/`FLASH_BIN_DIR` :85-86), and `run` also searches `/sd/apps`. There is no `export`, `unset`, `env` or `$HOME`, and `cd` with no argument goes to `/` (:197). ADR 064 gives a spawned child the app's `environ` (libdune `setenv`), but the shell never puts its variables there.
- **Silent truncation (owner rule: error or grow, never truncate silently).**
  - `ctrl_for` (shell_cmds.c:2572-2588) keeps at most `FOR_WORDS_MAX` 32 words and `FOR_WORDS_BYTES` 256 bytes.
  - Audit addition: a command keeps at most 22 words (`expand_tokenize(..., 22)` at :1736 and :1827), and `expand_words` stops at `maxargv` (:1320) without a message.
  - Audit addition: `duneos_bin_args_raw` caps argc at the caller's `maxargv` without a message (bin_args.h:81).
- **Three builds of one source.** `shell_cmds.c` is built three ways (`SHELL_SH`, `SHELL_FULL`/`SHELL_OLD`, `SHELL_THIN`; shell_config.h). It is included by usb_shell, uart_shell, jtag_shell, telnet_shell, g_shell and bin/sh. The host harness builds it as `SHELL_THIN` (tests/host/shell_unit_runner.c) and `SHELL_SH` (tests/host/shell_unit_sh.c).

## Scope

1. **`echo` follows BusyBox ash.**
   - Only leading words are options; `--` is not special, as in ash.
   - `-n` suppresses the trailing newline.
   - `-e` interprets `\\ \a \b \c \f \n \r \t \v \0NNN`.
   - `-E` disables interpretation; it is the default.
   - Combined forms (`-ne`, `-en`) work.
   - A leading word that is not made only of `n`, `e`, `E` after the `-` is printed literally, as in ash.
2. **Redirections.**
   - `2>FILE`, `2>>FILE` and `2>&1` (including `2>/dev/null`) apply to the stage that carries them, with POSIX ordering: `cmd >f 2>&1` sends both streams to f; `cmd 2>&1 >f` sends stderr to the previous stdout.
   - `1>`, `1>>` and `0<` are synonyms of `>`, `>>` and `<`.
   - Any other `N>`, `N>>`, `N<` or `N>&M` is refused before the line runs: `shell: unsupported redirection 'N>'`, status 2, nothing executed.
3. **Diagnostics on stderr.**
   - `duneos_bin_err` and `duneos_bin_badopt` write to fd 2.
   - The shell's own error lines (`command not found`, `syntax error`, refusals) go to its stderr.
   - A child's fd 2 reaches the console of the shell that launched it, and is not captured by that stage's `>`, unless `2>` or `2>&1` says otherwise.
   - This holds in every shell backend (usb, uart, jtag, telnet, g_shell, sh).
4. **Exit statuses.** Operand failure is 1. A usage error or unknown option is the exit status the BusyBox applet gives (1 for the coreutils applets), except `grep` and `test`/`[`, which use 2.
   - `grep`: 0 when a line matched, 1 when none did, 2 on a usage error, bad pattern or unreadable file. With several files, any unreadable file gives 2, as in BusyBox.
   - `ping`: 0 when at least one reply arrived, 1 otherwise (see Q3). Only the exit status of ping is in this spec; its flags and output lines belong to LINUX-02.
   - `cat`, `mkdir`, `mv`, `rm`, `wc`, `head`, `tail`, `find`, `du`, `df`, `cp`, `sed`, `touch`: 1 if any operand failed, after processing the others (ADR 033 §4).
   - `start`, `stop`, `restart`, `services`: 1 on a failure reported by the supervisor, 1 on a usage error.
5. **Unknown flags refused.**
   - Every bin under `apps/system/bin/` parses argv. An option it does not implement is refused with `<cmd>: invalid option -- 'x'` plus the usage on stderr, and the usage-error status.
   - This includes `ps`, `free`, `klog`, `battery`, `input`, `services` and `reboot`; LINUX-02 later adds the Linux flags of the commands it reshapes.
   - A bin that takes no operand refuses an unexpected operand the same way.
6. **`test` / `[`.**
   - An unknown operator or unary flag, or a wrong operand count, prints `test: <word>: unknown operand` (or the BusyBox wording) on stderr and returns 2.
   - `!` (negation), `-s`, `-r`, `-w` and `-x` are added. On a system with no owner or mode bits, `-r` means the file exists, and `-w`/`-x` follow `st_mode` as stat reports it; the reference page names this.
7. **`exit N`** sets status N (0-255, modulo 256) in all three builds. At top level of a resident shell, the shell ends with code N.
8. **`PATH`, `HOME`, `export`, `unset`, `env`.**
   - The shell has `PATH` (default `/bin:/sd/bin`) and `HOME` (default `/`; see Q5).
   - A command word without `/` is searched in `$PATH` order, appending `.dap`.
   - `run`'s extra `/sd/apps` step stays as it is (Out of scope).
   - `export NAME[=value]` puts the variable in the environment that spawned children inherit (ADR 064). `unset NAME` removes it from both. `env` lists the exported environment as `NAME=value` lines.
   - `cd` with no argument goes to `$HOME`.
9. **No silent truncation.**
   - The `for` word list, a command's word count and a bin's argv either grow to what the line needs, within the existing exec-args size, or refuse the line.
   - A refusal looks like `shell: too many words (max N)` or `<cmd>: too many arguments`, with status 2 for the shell and 1 for a bin.
   - Nothing runs with a shortened list.
10. **Compatibility-name hook, used by LINUX-02 and LINUX-03.**
    - On "command not found", the shell reads a text file of `old new` pairs (path: Q6). On a hit it prints `<old>: renamed to <new>; the old name will be removed in a later release` on stderr and runs `<new>` with the same arguments.
    - A miss costs one failed open. The file is not read on the hit path of a normal command.
    - This spec ships the hook with an empty file.
11. **Documentation.**
    - `docs/user/shell-scripting.md` and `docs/user/running-apps.md` describe `echo` options, the redirections, `PATH`/`HOME`/`export`/`unset`/`env`, the exit-status table and the limits that now produce errors.
    - `docs/dev/posix-conformance.md` updates the rows these change.
    - ADR 033 §3/§4 and ADR 034 "stderr" get an addendum saying they are delivered.
    - ROADMAP.md gets a row; CHANGELOG.md gets an entry.

**Builder rules.**
- **Git:**
  - Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`.
  - Never commit or restore `dependencies.lock`.
  - Every cycle runs `--no-ship`.
  - Commit before running the tests that read the git index.
- **Docs:** `docs/` is product documentation, with no ticket IDs, phases or board runs (test_wiki_is_product_docs.py).
- **Disk:** no worktree or build under `/tmp`; use DuneOS.harness-wt/_tmp/wt.
- **Secrets:** never print a WiFi secret in a log, test output or commit.

## Acceptance criteria

- [ ] AC1 — **`echo`.** New host test `tests/host/test_shell_linux01.c` is compiled for the THIN, SH and FULL/OLD builds and run by `make -C tests/host test`. In each build it asserts these outputs:
  - `echo -n a` gives `a` with no newline;
  - `echo -e 'a\tb'` gives `a<TAB>b\n`;
  - `echo -ne 'x\n'` gives `x\n`;
  - `echo -E 'a\tb'` gives `a\tb\n` (the literal characters);
  - `echo -q a` gives `-q a\n`;
  - `echo -- a` gives `-- a\n`.
- [ ] AC2 — **Redirections.** The same test, run against the shell's redirection plan (or a host stub that records the fds each stage gets), asserts:
  - `cmd 2>/tmp/e` binds fd 2 to `/tmp/e` and leaves `2` out of argv;
  - `cmd >o 2>&1` puts both streams in `o`;
  - `cmd 2>&1 >o` puts stderr on the console and stdout in `o`;
  - `cmd 2>>/tmp/e` appends;
  - `cmd 3>x` and `cmd 2>&3` run nothing, set `$?` to 2 and print `shell: unsupported redirection`;
  - no file named `&1` is ever created.
- [ ] AC3 — **Diagnostics to stderr.**
  - tools/dbt/tests/test_bin_diag_stderr.py reads `kernel/duneos_kernel/include/duneos/bin_args.h` from the git index and fails if `duneos_bin_err` or `duneos_bin_badopt` writes to anything but `STDERR_FILENO`/fd 2.
  - The same test fails if any file under `apps/system/bin/` writes a line starting with `"<cmd>: "` to `STDOUT_FILENO` on an error path. The detection rule is documented in the test.
- [ ] AC4 — **Exit statuses on host.** New host test `tests/host/test_bin_exit_codes.c` covers the pure decision units each bin uses (extract them like `kill_cli.c` where needed). It asserts:
  - `grep`: 0 / 1 / 2 for match / no match / bad pattern / unreadable file (2 when any file is unreadable);
  - `cat a missing b`: 1;
  - `rm missing`: 1;
  - `mkdir existing`: 1;
  - `mv missing x`: 1;
  - an unknown option for each bin of Scope 4: that bin's usage status;
  - `start nosuchapp`: 1.
- [ ] AC5 — **Flags refused.** tools/dbt/tests/test_bins_parse_argv.py, reading the git index, fails for every `apps/system/bin/*/` directory whose sources never read argv (`duneos_bin_args` / `duneos_bin_getopts` or an equivalent listed in the test). It is green after the change.
- [ ] AC6 — **`test` / `[`.** `test_shell_linux01.c` asserts in all three builds:
  - `[ a -foo b ]` returns 2 and prints on stderr;
  - `test -q x` returns 2;
  - `[ ! -e /nonexistent ]` returns 0;
  - `test -s` on an empty file returns 1, and on a non-empty file 0;
  - `[ a = a` (missing `]`) returns 2.
- [ ] AC7 — **`exit N`.** `test_shell_linux01.c` asserts that `exit 3` at top level of a THIN and of a FULL build reports code 3 to the host stub of `duneos_exit`, and that `sh -c 'exit 300'` gives 44.
- [ ] AC8 — **PATH and environment.** `test_shell_linux01.c` asserts:
  - with `PATH=/sd/bin:/bin`, a name present in both resolves to `/sd/bin/<name>.dap`;
  - with `PATH=/bin`, a name only in `/sd/bin` is "not found";
  - `export X=1` makes `X=1` visible in the environment snapshot passed to spawn (the host stub of `duneos_child_spawn*` records it), while a plain `Y=2` is not visible;
  - `unset X` removes it;
  - `cd` alone goes to `$HOME`.
- [ ] AC9 — **No truncation.** `test_shell_linux01.c` asserts that each of these refuses with status 2, prints a message, and runs the loop body zero times, or (if the Builder chose to grow) iterates over all the words; it never iterates 32 times:
  - a `for` over 40 words;
  - a `for` over 300 bytes of words;
  - a command of 30 words.

  A host test of `duneos_bin_args_raw` asserts that argc above `maxargv` returns an error the bin reports, never a shortened argv.
- [ ] AC10 — **Compatibility hook.** `test_shell_linux01.c` asserts:
  - with an alias file containing `oldcmd newcmd`, `oldcmd -x a` runs `newcmd -x a` and prints the rename notice on stderr;
  - with no alias file, "command not found" is unchanged and its status stays the current `SHELL_EXIT_NOTFOUND`.
- [ ] AC11 — **Board script.** `tests/board/linux-01-shell.yaml` exists, uses only `dbt shell script` step kinds, and checks on the board:
  - `echo -n a; echo b` gives `ab`;
  - `ls /nonexistent > /tmp/o` shows the error line on the console, and `cat /tmp/o` is empty;
  - `ls /nonexistent 2>/dev/null` shows nothing, status 1;
  - `grep zzz /init.yaml` gives status 1;
  - `[ a -foo b ]` gives status 2;
  - `export X=7; sh -c 'echo $X'` prints `7` (on a board that ships `sh`);
  - `for i in $(seq ...)` is replaced by a literal 40-word list, and gives status 2 or 40 iterations;
  - `ps -Z` gives the usage status with a usage line.
- [ ] AC12 — **Gates.**
  - `python3 tools/dbt.py test` is green.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on the CardPuter and the T-Embed.
  - `python3 tools/dbt.py buildall` passes.
  - `python3 tools/dbt.py system size --profile <p>` exits 0 for every cardputer-* and t-embed-* profile, with `boards/*/ram_budget.yaml` unchanged.
- [ ] AC13 — **Docs.**
  - docs/user/shell-scripting.md has sections titled for `echo`, redirections, environment (`PATH`, `HOME`, `export`) and exit statuses.
  - ADR 033 and ADR 034 each carry a dated addendum.
  - The CI pytest floor in `.github/workflows/ci.yml` is raised by the number of new pytest cases.

## Out of scope

- **`run` itself** and its `/sd/apps` search step (audit #27): `run` keeps its current behaviour, and its ADR 083 §4 reason is a follow-up.
- **Renaming commands, and changing any command's output format or flags** beyond refusal: that is LINUX-02.
- **Per-slot fd tables** (ADR 062 §1 keeps a global table). This spec routes fd 2; it does not change the table.
- **Shell features not listed above:** here-docs, `set -e`, arithmetic beyond today, `trap`.
- **Files and areas this spec does not touch:**
  - bspgen-generated files and `dependencies.lock`;
  - `boards/**`;
  - every `kernel/**` or `arch/**` file not in Files scope.

## Risks

- **fd 2 routing is kernel work on the hottest path.**
  - The shellpipe driver and the stdout relay must tell a child's fd 2 writes from its fd 1 writes, per writing task, while the fd table stays global.
  - A wrong binding can make every diagnostic vanish, which is worst under telnet or g_shell, or can loop the sink. The `s_in_sink` guard (shell_cmds.c:~270) must keep holding.
  - It changes the spawn path: LEG-37 applies and the board run is required.
- **The resident shell on the CardPuter (`SHELL_OLD`) was kept "byte for byte" by SCRIPT-04 on purpose.**
  - Every new feature here lands in it: its `.rodata` and `.data` live in the app's RAM data pool, and its stack is the scarce one.
  - The RAM budget check (AC12) is the guard; the 3 cold boots are the LEG-37 check.
  - Keep new buffers on the heap for the duration of a line, never static and never on the stack.
- **ABI.**
  - If fd 2 routing adds or changes an export (for example a shellpipe ioctl or a spawn variant), `DUNEOS_ABI_VERSION` is bumped to the next free number at merge. Main is at 16; PWR-03 and BALA-03 are at 17 on their branches, and NET-SVC-01 plans 17.
  - `duneos_slot_info_t` in libdune.h must stay in sync with supervisor.h if touched.
- **Behaviour change for scripts.**
  - In-tree scripts and `tests/board/*.yaml` that rely on exit 0 after an error, or on `echo -n` printing `-n`, will change result.
  - The Builder greps `tests/board/`, `boards/*/etc/*.sh`, `profiles/` and `docs/user/` and fixes every hit in the same change.
- **Sysbin size.** Bins grow (argv parsing in six bins that had none). `cardputer-release` is close to its block margin, so AC12 runs `system size` on it.
- **Index-reading tests read the last commit.** Commit before you measure.

## Open questions

- Q1 — Usage-error status: BusyBox's 1 for coreutils applets, or 2 everywhere (GNU's convention for some tools)?
  Default: BusyBox per applet (1), and 2 for `grep` and `test`/`[`, as ADR 083 says "BusyBox where it differs". The reference page lists the status per command.
- Q2 — Redirections: implement `2>`, `2>>` and `2>&1` (Scope 2), or refuse every `N>` for now?
  Default: implement those three and refuse the rest. A refusal-only spec would leave Scope 3 untestable from the shell, and the owner listed the three forms.
- Q3 — `ping` exit status: BusyBox (0 if any reply, 1 otherwise, including a resolve failure) or iputils (2 on a resolve or usage error)?
  Default: BusyBox (0/1), per ADR 083. LINUX-02 keeps it.
- Q4 — Apply the no-truncation rule to the command word count (22) and bin argv caps as well, or only to `for`?
  Default: all of them, since the owner's rule is "never truncate silently" and the same code path truncates. The owner can narrow it to `for`.
- Q5 — `$HOME`: `/`, `/data`, or `/sd`?
  Default: `/`, which matches today's `cd` with no argument and has no dependency on a mounted SD. It can be overridden by `export HOME=...` in a profile script.
- Q6 — Path of the compatibility-name file?
  Default: `/etc/shell/renamed` in the sysbin: one small text file, owned by the shell, with no Linux counterpart. Its ADR 083 §4 reason (BusyBox uses applet symlinks, which LittleFS images here do not carry) goes in the spec text and the reference page.
- Q7 — `-r`/`-w`/`-x` with no permission bits on FAT/LittleFS: from `st_mode`, or always true when the file exists?
  Default: from `st_mode` as the VFS reports it, documented.

## Decisions (2026-12-22)
- Renamed commands keep no alias: Q6's compatibility-name file is dropped. Every other default kept (Q1-Q5, Q7).
- Builders never run git reset/restore/checkout -- <path>/stash/worktree remove/commit --amend; never commit or restore dependencies.lock; board runs are the orchestrator's. ABI: take the next free number at merge (PWR-03, BALA-03, NET-SVC-01, NET-CORE-02a also bump it).

## Board runs round 1 (orchestrator, 2026-12-22) — changes requested
Branch f11f0469 (merged with origin/main). Logs: `DuneOS.harness-wt/_tmp/br/l01-*`. Smoke 3/3 on the M5Stack Core, the T-Embed and the Guition (the Guition's first smoke right after its flash failed once, then 2/2; to re-check).
`tests/board/linux-01-shell.yaml`: M5 12/13, Guition 10/13, T-Embed 11/13.
1. **Bug, PSRAM boards (T-Embed, Guition):** the 40-word `for` prints `shell: too many words (max 32)` and then the shell never reports a status nor returns the prompt (runner `[exit None]`, 30 s timeout). The M5 (no-PSRAM resident shell) passes the same step. The refusal is also written with `sh_outln` (stdout, `shell_cmds.c:1530`); a diagnostic belongs on fd 2. Fix both, with a host test of the PSRAM line-runner path that fails today.
2. **Script, not the shell:** the steps that need a bin fail where the profile does not carry it in flash: `sh` is absent on the M5 (no PSRAM, excluded from cli-core) and on the Guition default; `grep` is absent from the T-Embed and Guition default flash, and the T-Embed then ran a stale `grep` from its SD card (exit 0 on no match). The board script must only run a bin the image carries in flash: split the bin-dependent steps per board (or a step guard the runner already has), and say in the header which profile each board uses. Do not deploy to the SD card.
3. Re-run AC set on all four boards is the orchestrator's after the fix (CardPuter still unplugged).

Builder answers (round 2):
- Item 1's "stdout, `shell_cmds.c:1530`" is stale: in `sh`, `sh_outln` already wrote to fd 2; in the resident shells `sh_outln` is `diag_ln`, which obeys `2>`/`2>&1` and otherwise writes to the console, that shell's stderr. The resident build is unchanged for that reason.
- Root cause was the drain order, not the write count: `child_drain` emptied the stdout relay before the stderr relay, so a refusal still waiting there landed after (or, cut in 64-byte pieces, around) the sentinel. A child's fd 1 and fd 2 are now drained in write order through a 16-run order log (`duneos_stdio_order_t`, `stdout_relay.c`, 34 B per child). No ABI change.
- Item 2: the board script is split by what each profile carries in flash: `linux-01-shell.yaml` (ls/cat/ps and the shell itself, every board), `-resident` (CardPuter, M5 Core), `-sh` (T-Embed), `-grep` (M5 Core); the Guition runs the base script only. `test_linux01_board_scripts.py` checks each script's bins against the tracked profiles' `apps_flash`. Nothing is deployed to the SD card.

## Board runs round 2 (orchestrator, 2026-12-23)
Tree f8e8247d (origin/main 4545f527 merged, ABI 18). Boots are `reboot`s on the CardPuter and the T-Embed; the M5 resets when its port is opened. No canary, watchpoint or task-watchdog record.
| Board | smoke ×3 | `-shell` | per-board scripts | Boot-stack margin | Internal free |
| --- | --- | --- | --- | --- | --- |
| M5Stack Core | 8/8 each | 11/11 | `-resident` 4/4, `-grep` 3/3, `m5core-01` 21/21 | 1332 B | 147444 |
| T-Embed | 8/8 each | 11/11 | `-sh` 4/5 | 1144 B | 262047 |
| CardPuter | 8/8 each | 10/11 | `-resident` 4/4 | 1112 B | 122996 |
- **The hang of round 1 is gone:** the refused 40-word `for` returns status 2 and the prompt on the T-Embed.
- **The two failures have one symptom:** status 2 is right, the text `too many words` does not reach the host. It is intermittent and depends on the length of the typed line (five tries each): 50 characters 10/10, 113 characters 8/10, 195 characters 8/10. It never happened on the M5, whose console is a UART. This fits the CDC transmit drop MAIN-FIX-02 fixes (`cdc_write` loses bytes when its FIFO is full, here with the echo of the line). Not proven until the same scripts pass on a tree that holds MAIN-FIX-02.
- Open: those two scripts again after MAIN-FIX-02 is merged; the Guition (`-shell` and three boots).

## Merge with MAIN-FIX-02 (orchestrator, 2026-12-23) — changes requested
factory/main-fix-02 is merged into this branch: LINUX-01 lands after it. `make -C tests/host test` is red on one real conflict of behaviour:
- `test_shell_one_write` (MAIN-FIX-02 E2) wants `echo text` to reach the console as ONE write, text and terminator together, so that a kernel log record cannot separate a line from its newline. LINUX-01's `echo` writes the text, then the newline. Measured on the T-Embed with MAIN-FIX-02 alone, through `/bin/sh`: 5 of 1260 lines cut from their newline by a racing log record.
Do:
1. `echo` hands its whole line, escapes expanded and terminator included, to the output in one write whenever it fits the writer's window; a longer line keeps its terminator in the last write. `-n` adds nothing. This holds in the three shell builds (resident thin, resident full, `/bin/sh`).
2. The same for the shell's own one-line outputs in `/bin/sh`: no path writes a line and its newline separately, on fd 1 or fd 2, except the documented out-of-memory fallback of `shell_errline`.
3. Keep `test_shell_one_write` as MAIN-FIX-02 wrote it, and add the `/bin/sh` build and `echo -e`/`-n` cases.
4. RAM: no new static buffer; the stack of `sh` and of the resident shells must not grow by more than a few tens of bytes. Report `test_main_task_stack_floor` and the shells' measured frames.
5. `duneos_bin_args` cuts a `<` path longer than 255 characters without a word (`bin_args.h:141`). Refuse it instead: this spec's own no-silent-truncation rule.
The test glue the merge needed is already in (`test_free_output`: a `duneos_exit` stub and the format flag).
Board runs are the orchestrator's: the two scripts that lost a message, on the CardPuter and the T-Embed, and the racing script.

## Board runs round 3 (orchestrator, 2026-12-23), tree 2316ebc9 (MAIN-FIX-02 and origin/main 7cdc9082 merged)
Boots are `reboot`s on the T-Embed and the CardPuter. No canary, watchpoint or task-watchdog record.
| Check | T-Embed | CardPuter | M5Stack Core |
| --- | --- | --- | --- |
| smoke ×3 | 8/8 each | 8/8 each | 8/8 each |
| `linux-01-shell` | 11/11 | 11/11 | 11/11 |
| per-board scripts | `-sh` 5/5 | `-resident` 4/4 | `-resident` 4/4, `-grep` 3/3, `m5core-01` 21/21 |
| refusal text after 50, 113 and 195 typed characters, ×5 each | 15/15 | 15/15 | not run |
| 1260 `echo` lines against a background logger | 0 lost, 0 cut (918 records) | 0 lost, 0 cut (1136 records) | not run |
| shell stack, peak / reserved | 4640 / 6656 B | 5680 / 11264 B | not read |
- **The two failures of round 2 are gone.** With MAIN-FIX-02 alone the T-Embed cut 5 of 1260 lines from their newline; now none.
- The T-Embed and the CardPuter ran `t-embed-default` and `cardputer-default` plus `test_netmem` and `ap_smoke` in flash. No SD card was written.
- Open: the Guition (`linux-01-shell` and three boots).

## Board runs round 4 (orchestrator, 2026-12-23), tree 49a3f477 (origin/main 67b6ca3b merged)
| Check | T-Embed | CardPuter | M5Stack Core |
| --- | --- | --- | --- |
| smoke ×3 | 8/8 each | 8/8 each | 8/8 each |
| shell scripts | 11/11, `-sh` 5/5 | 11/11, `-resident` 4/4 | 11/11, 4/4, `-grep` 3/3 |
| `wdt-ls-01` | 5/5 | 5/5 | 5/5 |
| `free-output` (`-arena`) | 2/2 | 2/2, 2/2 | 2/2 |
| others | `posix-rerun` 41/41 | — | `m5core-01`, `profile-groups-m5` |
| refusal text, 15 tries | 15/15 | 15/15 | — |
| 1260 `echo` lines against a logger | none lost; one had a kernel record printed in its middle | none lost, none cut | — |
- PC: host suites rc 0; pytest 4304 passed and two `test_ci_matrix` cases red because two temporary board-run profiles sat in `profiles/` at that moment; both pass once they are gone.
- The kernel record inside a line is what a shared console does (Linux prints kernel messages over a program's output too). The end marker was never lost.
- Open: the Guition.

## After the PR review (orchestrator, 2026-12-23), tree 94574a1a
CI found two defects the bench had not: a `write()` result ignored in `bin_args.h` (an error under the fortified flags of CI's compiler; reproduced with `-O2 -D_FORTIFY_SOURCE=2`, now clean over every host suite), and `bala` 3492 B short of exec pool on the M5 Core with WiFi up. The budget still used the 68832 B pool from before RAM-04; the boot log of this kernel says 74320 B. With it, `exec_keep_bytes` is 48080 and `uart_shell`, `btn_gpio`, `battery_daemon` and `bala` take 72324 B.
M5 Core on this tree: smoke 8/8 ×3, `linux-01-shell` 11/11, `m5core-01` 21/21, and `bala probe` (reads only, no motor) loads and runs beside a resident `wifi_daemon`: pool 26780 of 74320 B used before it, no `alloc failed`. The T-Embed and the CardPuter do not link anything that changed here except one branch in `duneos_bin_args_die()`.
Left out, older than this branch: `exit` with no argument returns 0 instead of the last status in the plain shell.

## Guition (orchestrator, 2026-12-23), tree 2060e93a
JC4880P443C, `guition-jc4880p443c-default`: smoke 8/8 ×3, `linux-01-shell` 11/11, `free-output` 2/2, `sd-write-01` 21/21, no `previous reset:`, no canary or watchpoint line. This run also covers MAIN-FIX-02, merged the same day with the owner's agreement without a new pass on this board.
- `sd-write-01` stopped `logd` expecting status 0; `stop` now returns 1 for a service that is not there, as it should: the script takes either.
- Not run here: `wdt-ls-01` is not made for this board. Its profile carries no `/bin/sh`, so a `for` line answers `sh: command not found`, and `jtag_shell` does not watch for Ctrl-C while a command runs. Both are on main already and have their own follow-ups.
All four bench boards have run this branch: the delivery condition is met.
