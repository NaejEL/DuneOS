# SPEC — SHELL-RUN-01: `run` goes away, an app starts by its name, `&` is a job

Status: APPROVED (owner 2026-12-23: run is removed, apps start by name, & as on Linux; the other defaults taken by the orchestrator)
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/system/bin/sh/**, apps/system/bin/start-stop-daemon/**, apps/system/bin/iw/iw.c, apps/system/bin/wpa_cli/wpa_cli.c, apps/system/bin/nano/nano.c, apps/system/usb_shell/**, apps/system/uart_shell/**, apps/system/jtag_shell/**, apps/system/telnet_shell/**, apps/system/telnetd/**, apps/user/g_shell/**, apps/user/files/files.c, apps/user/settings/settings.c, apps/user/launcher_core/**, apps/system/iconcache/**, apps/user/infrared/infrared.c, apps/user/nfc/**, apps/user/subghz/**, apps/user/poll_smoke/**, apps/user/sock_smoke/**, apps/user/test_block/**, apps/user/test_hang/**, apps/user/test_netmem/**, apps/user/test_pinmux/**, apps/user/test_posix_env/**, apps/user/test_posix_signals/**, apps/user/test_posix_sock/**, apps/user/test_posix_threads/**, apps/user/test_pthread/**, apps/user/test_spawn/**, apps/user/posix_suite/**, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/spawn_core.c, kernel/duneos_kernel/src/child_table.c, kernel/duneos_kernel/include/duneos/spawn_core.h, kernel/duneos_kernel/include/duneos/child_table.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/libdune.h, profiles/**, boards/m5stack-core/ram_budget.yaml, boards/m5stack-cardputer/ram_budget.yaml, boards/lilygo-t-embed-cc1101/ram_budget.yaml, tests/host/**, tests/board/**, tools/dbt/**, docs/**, project/**, mkdocs.yml, CHANGELOG.md, ROADMAP.md, CLAUDE.md, .github/workflows/ci.yml, specs/SPEC-shell-run-01.md
Depends on: LINUX-04 and LINUX-02 merged (`/proc`, `kill PID`, `killall`, `sleep`). See Q1.
Delivered when: the verifier approves, CI is green, and the orchestrator has run AC14 to AC17 on the CardPuter, the T-Embed and the M5Stack Core. The spawn path and the resident shells change, so LEG-37 applies: no merge before the board runs. The Guition runs the same script when it is on the bench. Until then it is a row in `project/roadmap/board-runs-pending.md`.
Verified: factory-run-20261223-231749

## Context

ADR 083 rule 4 allows a command that Linux does not have only with a written reason. `run` has none (audit finding #27), and LINUX-01 left it out of scope. Owner, 2026-12-23: `run` is not a Linux command, and an app is started by typing its name, wherever it is installed. Old names go away at once, with no alias, and every in-tree user migrates in the same change.

Kernel, shell and script facts are from factory/linux-04 9ee01628.

**Lookup today**
- A command word is searched in `$PATH`, default `/bin:/sd/bin` (`shell_cmds.c:98`, `bin_path` :450). An app in `/sd/apps` therefore needs `run`. `docs/user/running-apps.md` already says the opposite.
- `run`, scripts (`NAME.sh`) and the hand-off to `sh` ignore `$PATH`. They use a fixed list, `/bin`, `/sd/bin`, `/sd/apps` (`shell_run_path.h:16`).
- A word with a `/` runs by path on the PSRAM boards only. The other shells need `run` for it (`cmd_path` is under `#ifndef SHELL_OLD`).

**Who else holds a search order**

| Place | Order | Agrees |
| --- | --- | --- |
| `loader.c:2124` `s_scan_dirs` (also the boot fallback scan) | /bin, /sd/bin, /sd/apps | yes |
| `spawn_core.c:169` (`posix_spawnp`) | same, never reads `PATH` | by default only |
| `lc_catalog.c:126`, `lc_session.c:21`, `iconcache_scan.c:9`, `files.c:74`, `settings.c:118` | same | yes |
| `wifi.c:124`, `wifiscan.c:130` (starting their daemon) | /bin, /sd/bin | a prefix of it |
| `test_posix_env.c:64`, `test_posix_signals.c:211`, `posix_suite/spawn/spawn.c:166` (finding their own image) | **reversed** | **no**: they can spawn an older copy on the card |
| usb, uart, jtag, telnet, g_shell | `shell_cmds.c` for all five | one copy |

**What a lone `cmd &` does today**

| | Resident shell, no PSRAM (`SHELL_OLD`: CardPuter, M5 Core) | Resident shell, PSRAM (`SHELL_THIN`: T-Embed, Guition) | Inside `/bin/sh` (PSRAM: scripts, lists, pipelines, redirections) |
| --- | --- | --- | --- |
| Launch | `run -b`: loads the image to read its name, unloads it, loads it again as a service (`run_background` :715) | the same code | a child of `sh` |
| Prints | `[bg] NAME` | `[bg] NAME` | `[1] PID` |
| `$!` | always 0 | always 0 | the pid |
| Output | dropped: the app has no parent to read it | dropped | shown while `sh` waits |
| Second instance | refused (`already running`) | refused | allowed |
| Exported variables | not passed on | not passed on | passed on |
| `jobs`, `wait` | not found | go to `sh`, which does not know the app | work |
| With `>` or `2>` | refused | goes to `sh`, and **the prompt is held until the job ends** | `>` works, `2>` is refused |
| End of the shell | the app goes on | the app goes on | `sh` first waits for its jobs |

**Memory facts (measured on the shipped builds)**
- `child_ext_t` is 1136 B: two 512 B output buffers and the bookkeeping. A child also needs two semaphores of 84 B. `sizeof` is the same on the three boards.
- A child whose manifest has no `heap_size` borrows the captured pool, 8 KiB without PSRAM (`supervisor.c:1875`). The detached launch does not.
- A parent may have 6 children, and the whole system 8 (`child_table.h:23`).
- When a slot ends, the kernel stops its children (`child_table.c:213`).

## Scope

### 1. One search path
- `PATH` defaults to `/bin:/sd/bin:/sd/apps`. `snake` runs whether it is in flash or on the card.
- Commands, scripts (`NAME.sh`), Tab completion of the command word and the hand-off to `sh` all follow `$PATH`. If `$PATH` has no `sh`, the hand-off tries `/bin/sh`: on Linux the shell's own syntax does not depend on `PATH`.
- A word already ending in `.dap` is looked up as typed: `snake.dap` works.
- A word with a `/` is a path in every shell, relative to the current directory, with `.dap` added when missing. A name found only in the current directory needs `./name`, as on Linux.
- A path that does not exist gives `NAME: not found` and status 127, as in ash (today `cannot start`, 126).
- `posix_spawnp` searches the caller's `PATH` when its environment has one, else the same default. POSIX asks for this, and it changes no signature.
- The three test programs with the reversed list use the common order.
- **Cost on a missing command:** one more failed lookup, in `/sd/apps`. An app on the card already costs two misses before the hit.

| Board state | Extra cost of the `/sd/apps` miss |
| --- | --- |
| Card mounted | one FAT directory search: a few sectors, estimated 5 to 20 ms with 40 apps |
| Card removed after boot, or ejected | none: `fat_stat` answers without touching the bus |
| No card since boot | `/sd` is not a mount yet, so the lookup goes to the flash root: one short directory search, estimated 1 to 2 ms |

  The `/bin` miss itself is already paid today. It is estimated at 6 ms on the CardPuter and 7 ms on the M5 Core, from FLASH-LOOKUP-01's read counts, and that spec cuts it. AC15 measures all of this.
- A missing card prints nothing: the command is simply `not found`.

### 2. `run` disappears
- No built-in, no bin, no alias, no hint. `run x` answers `run: command not found`, status 127.
- Its line in `help`, its entry in completion and its branch in the hand-off scanner go too.
- `help` no longer says that commands live in two directories.

### 3. `cmd &` is a job of the shell that read it
This holds in all five resident shells, on both kinds of board, for one external command with or without redirections (`<`, `>`, `>>`, `2>`, `2>>`, `2>&1`).
- **Start:** prints `[1] <pid>` (the POSIX form, already used by `sh`), sets `$!`, `$?` is 0, and the prompt returns at once. `$!` keeps its value in a line handed to `sh`.
- **Environment and arguments:** as for a foreground command. Two instances of the same program may run, as on Linux.
- **Output:** fd 1 and fd 2 reach that shell's terminal, or the redirection target, while a command runs and while the prompt waits for a key. As on Linux, it can land in the middle of a line being typed. `jtag_shell` and `g_shell`, whose reads block today, must also show it without waiting for a key.
- **End:** the report comes only just before a prompt, never inside a command's output, in BusyBox's form: `[1]+  Done                       sleep 5`, `Done(3)`, `Terminated`, `Killed`. `sh` uses the same form.
- **`jobs` and `wait [%N|PID]`** are built-ins of the resident shells. A typed line made only of them no longer goes to `sh`.
- **Stopping:** `kill <pid>`, `kill $!`, `killall NAME`. Ctrl-C reaches the foreground command only.
- **Limit:** three jobs per shell, as in `sh`. Ended jobs are cleared first, then a fourth is refused with `shell: too many jobs`, status 1, nothing started. Three jobs, `sh` and a four-stage pipeline are exactly the kernel's eight.
- **Memory:** a job without `heap_size` uses the kernel heap, as `run -b` did. It must not hold the 8 KiB captured pool, which would limit a daemon to 8 KiB and take the pool from every later command. The background mark needs no new export and no signature change.
- **Refused with a message, never reinterpreted:** `&` on a built-in, a function, a script or a group; `a && b &`; and, on a board without PSRAM, a pipeline followed by `&`.

**Choices compared (RAM per background app, on top of what the app itself costs)**

| Choice | RAM | Linux semantics | Verdict |
| --- | --- | --- | --- |
| Keep the detached launch, print the pid | 0 | output still lost, no `wait` | refused: the defect stays |
| **A child of the shell, drained by the shell** | about 1.3 KB of kernel heap while the job lives, and at most 230 B for the job table while any job lives; 0 when none | all of the above | **chosen** |
| `posix_spawn` with the terminal's descriptor as fd 1 and 2 | about 1.1 KB and a descriptor | lines without a carriage return, because no tty layer adds one; impossible in `g_shell` | refused |
| A kernel terminal per app, written to directly | a few bytes | the closest to Linux | needs a line discipline in the console drivers and a new export; recorded in ADR 059 as the later path |

**Shell code.** From the current objects, the job functions of `sh` weigh 1356 B and the `run` code that goes away is at least 620 B: about +730 B in the exec pool per resident shell without PSRAM. The two largest frames of today's launch path (`run_app` 1008 B, `run_bg_stmt` 656 B) go away, so no shell stack grows.

### 4. What outlives the shell
- **Every shell:** when the shell ends (`exit`, `kill`, leaving `g_shell`), its jobs get TERM, as at a terminal hang-up.
- **Telnet:** the service survives the session, so it ends the session's jobs itself when the client leaves. Otherwise a job would block for ever on a buffer nobody reads.
- **A service for this boot:** a new bin, `start-stop-daemon`, the BusyBox applet that does exactly what `run -b` did. Subset: `start-stop-daemon -S -b -x PATH [-- ARGS...]`.
  - It has no terminal, and its output goes nowhere (BusyBox sends it to `/dev/null`).
  - If that program already runs, it prints `PATH is already running` and the pid, status 1.
  - Any other flag, `-K` and `-S` without `-b` included, is refused by name.
- **A service for every boot:** `init.yaml`, the service manager.
- **Not provided:** `nohup` and `setsid`. Both replace themselves with the command and keep its pid. DuneOS has no `exec`, so `$!` would name a program that has already ended.

### 5. Named deviations that remain
They go in `docs/user/shell-scripting.md` with their reason.
- `exit` ends the jobs, where BusyBox ash leaves them running: the shell's task is what reads a job's output, and the kernel stops the children of an ended app.
- At most three jobs: eight child records for the whole system.
- No `fg`, `bg` or Ctrl-Z: a task cannot be suspended at an arbitrary point.
- `sh` waits for the jobs of its text before it ends. A script or a list on a PSRAM board therefore holds the prompt until they finish. Use `start-stop-daemon` in a script (Q4).
- `cmd &; next` is accepted, where Linux reports a syntax error. `dbt shell` depends on it.

### 6. In-tree users
Every use migrates in this change:
- **Board scripts:** 28 files and 182 commands of `tests/board/*.yaml`, 50 of them `run -b`, and their comments. `net-core-01-kill-loop.yaml` uses `start ap_smoke ARGS`, which `start` refuses: it becomes `ap_smoke ARGS &` with `status: 0`.
- **PC tools:** `dbt screenshot --app` sends `NAME > /dev/null 2>&1 &` and expects `[N] PID`; the `cli.py` help; `posix_profile.yaml` (`posix_spawnp`); the ledger's script parser; the 14 pytest files that quote `run`. `dbt shell run` is a dbt verb and stays.
- **`dbt shell` runner:** it still finds its end mark when a job has just printed on the same line.
- **Apps and headers:** usage comments, and the hint in `iw` (`wifi_daemon &`).
- **Scripts under `boards/*/etc`:** none uses `run`; their header comments are checked.
- **Docs:** running-apps, shell-scripting, bala, infrared, nfc, commands, kernel-internals, screenshots, network-memory, psram-app-exec, posix-conformance; addenda to ADR 032, 037, 059, 066, 074 and 083; ROADMAP, CHANGELOG, CLAUDE.md, the CI pytest floor.
- **RAM ledgers:** a daemon started with `&` now costs the shell about 1.3 KB. The `net_ram` ledgers get that as a named holder. No floor is lowered.

**The rewrite, for this change and for each branch when it merges**

    s/(command: ["']?|(;|&&|\|\|) )run -b ([^;|&"']*[^;|&"' ])/\1\3 \&/g
    s/(command: ["']?|(;|&&|\|\|) )run /\1/g

Then, by hand:
1. `git grep -nE '\brun (-b )?[a-z_/.]'` for comments, docs, C headers and pytest strings.
2. `run X`, where X is only in the current directory, becomes `./X`.
3. A background app that keeps printing while later steps run gets `> /dev/null 2>&1 &`. Otherwise the runner cannot see the prompt.
4. `[bg] NAME` in an expectation becomes `\[[0-9]+\] [0-9]+`.
5. A `start NAME` or `restart NAME` that relied on an earlier `run -b NAME` becomes `NAME &`: a job leaves no stopped record.
6. The new daemon name when LINUX-03 is in the tree (`wpa_supplicant &`).

| Branch | What it adds to the common files |
| --- | --- |
| linux-02 | `linux-02-commands-net.yaml` (1); hints in `wpa_cli.c` and `nano.c`; a comment in `child_table.h`. Done here if it merges first (Q1) |
| linux-03 | `linux-03-daemons.yaml` (1); `telnetd.md`, `wpa-supplicant.md`, `hostapd-conf.md`, `access-point.md`; the end-of-session rule moves from `telnet_shell.c` to `telnetd.c` |
| net-svc-01 | 8 scripts `net_svc_ac30` to `ac34` (37 commands); `networking.md`, `hostapd-conf.md`, `access-point.md`; `test_net_svc_01b_residue.py` |
| ram-05 | `ram05_flash_load.yaml` (6), `ram05_heap_map.yaml` (3) |
| flash-lookup-01 | no script; same function in `shell_cmds.c` (Tab completion): keep its `d_type` test and this spec's `$PATH` walk |
| input-isr-01, pwr-03, pwr-03-clean | nothing new: take main's side of the `run` lines, then run the guard |
| bala-03 | its own edits of `bala-*.yaml`, `led-m5.yaml`, `test_bala_board_scripts.py`, `bala.md` |
| net-send-01 | `net_send_sink.yaml` (17), `net_send_source.yaml` (16), `test_net_ram_board_scripts.py` |

The guard of AC10 is red on each branch until its rewrite is done.

**Builder rules**
- Never `git reset`, `git restore`, `git checkout -- <path>`, `git stash`, `git worktree remove` or `git commit --amend`. Never commit or restore `dependencies.lock`. Every cycle runs `--no-ship`.
- Commit before running tests that read the git index. No worktree and no build under `/tmp`. No serial port.
- `docs/user` and `docs/dev` are product documentation: no ticket IDs, phases or board runs.

## Acceptance criteria

Host tests run under `make -C tests/host test`; "three builds" means THIN, SH and FULL/OLD.

- [ ] AC1 — **Search path.** A host test asserts in the three builds:
  - with the default `PATH`, a name found only in `/sd/apps` runs, and a name present in all three runs from `/bin`;
  - with `PATH=/bin` it is `not found`, status 127;
  - a script follows the same variable; `snake.dap` and `snake` run the same file;
  - `./x`, `/sd/apps/x` and `/sd/apps/x.dap` run by path; `./nope` gives 127;
  - Tab completion offers an app of `/sd/apps`;
  - on THIN, a `for` line still runs with `PATH=/sd/bin`.
- [ ] AC2 — **One order.** `tools/dbt/tests/test_app_search_order.py` reads the git index and fails if a hard-coded list of app directories differs from the shell's default `PATH`. A list that is a prefix of it passes. A fixture in `tmp_path` proves it catches a reversed list.
- [ ] AC3 — **`posix_spawnp`.** `test_spawn_actions` asserts that a `PATH` in the caller's environment is followed, that none gives the default order, and that an unknown name is `ENOENT`.
- [ ] AC4 — **`run` is gone.** In the three builds `run ls` prints `run: command not found`, status 127, and launches nothing. `help` and completion do not contain `run`.
- [ ] AC5 — **Jobs in the resident shells.** A host test for THIN and OLD asserts:
  - `job a b &` prints `[1] <pid>`, `$!` is that pid, `$?` is 0, and the call returns while the job lives;
  - its output reaches the console while the shell waits for a key and while a foreground command runs;
  - `job > f 2>&1 &` puts both streams in `f`;
  - `jobs` lists it, `wait %1` returns its status, `wait 99999` returns 127;
  - the end report appears only before a prompt, for codes 0, 3, 137 and 143, with the exact strings of BusyBox's `showjob()` (the test names the BusyBox version it was checked against);
  - a fourth job is refused with status 1 and starts once one has ended;
  - Ctrl-C during a foreground command does not touch a job;
  - every form Scope 3 refuses prints a message and starts nothing.
- [ ] AC6 — **Blocking consoles.** Host tests show that a shell built with `SHELL_CONSOLE_BLOCKS`, and `g_shell`'s loop, show a job's output without a key press.
- [ ] AC7 — **Captured pool.** A host test asserts that a background child with `heap_size` 0 does not take the pool and that a foreground child started after it does.
- [ ] AC8 — **End of a session.** A host test asserts that when the telnet peer closes, every job of the session gets TERM and is reaped, and that the next session starts with an empty table.
- [ ] AC9 — **`start-stop-daemon`.** Its argument unit is host-tested: the accepted form, arguments after `--`, the already-running message and status, and each refused flag. The bin declares `FS_READ` and `FS_WRITE`. `docs/user/commands.md` describes it.
- [ ] AC10 — **No user left.** `tools/dbt/tests/test_no_run_command.py` reads the git index and fails on `run` used as a device command in `tests/board/**`, `boards/*/etc/**`, `profiles/**`, `docs/user/**`, `docs/dev/**`, `apps/**`, `sdk/**` and in the strings `tools/dbt` sends. The rule is written in the test. `dbt shell run` and English prose pass. A fixture proves it catches `command: run x`, `command: a; run -b x` and a doc's `$ run x`.
- [ ] AC11 — **PC tools.** `test_screenshot.py` covers the new launch line, its `[N] PID` answer and `not found`. A runner test feeds job output on the same line as the end mark and still gets the status.
- [ ] AC12 — **Size.** From the built images, before and after:
  - code of `usb_shell` (CardPuter) and `uart_shell` (M5 Core): at most +900 B;
  - their `.rodata` + `.data` + `.bss`: at most +64 B;
  - `sizeof(app_slot_t)` and kernel `.data` + `.bss`: +0 B;
  - no shell `stack_size` raised, and the deepest path summed in ADR 074's addendum;
  - `start-stop-daemon`: at most 2 flash blocks.

  `python3 tools/dbt.py system size --profile <p>` passes wherever the parent passes. Where the parent is already short (launcher + iconcache on the CardPuter), the report gives both figures and the difference is at most the shell's own growth.
- [ ] AC13 — **Gates.** `python3 tools/dbt.py test`, `buildall`, `system check` for every profile, and `python3 tools/dbt.py flash kernel --build-only` for the CardPuter, T-Embed, M5 Core and Guition pass with no new warning. `DUNEOS_ABI_VERSION` and the export table are unchanged. Each addendum of Scope 6 is present.
- [ ] AC14 — **Board, orchestrator.** `tests/board/shell-run-01.yaml` passes on the CardPuter, the T-Embed and the M5 Core, using only bins their profiles carry in flash (checked by a pytest, as for LINUX-01):
  - `run ls` gives 127; an app of the profile starts by its bare name;
  - `sleep 30 &` prints `[1] <pid>`; three more commands run; `ps` still shows that pid; `kill $!`; the report says `Terminated`;
  - `ls / &` shows the listing; `ls / > /tmp/o 2>&1 &`, `wait`, `cat /tmp/o` shows it too;
  - two `sleep 2 &` give jobs 1 and 2; `wait` returns 0; four `sleep 20 &` give one refusal;
  - `start-stop-daemon -S -b -x /bin/sleep -- 60` gives 0, the same line again gives 1, `killall sleep` ends it.

  `smoke.yaml` passes three times on each board. One `net_ram` script and one `bala` script pass after the rewrite.
- [ ] AC15 — **Board, orchestrator: lookup time.** Median of ten `nosuchcmd`, host-side, parent and branch, with a card, after `umount /sd`, and booted without a card. The branch adds at most 30 ms with a card and 10 ms without. An app found only on the card starts by its name on each board that has a card reader.
- [ ] AC16 — **Board, orchestrator: RAM.** `MemFreeBytes` before, with one `sleep` job, with three, and after `wait`, twice. A job costs at most 1400 B more than the same program started by `start-stop-daemon`. After the second round the figure is within 64 B of the first.
- [ ] AC17 — **Board, orchestrator: sessions and LEG-37.** On a board with the telnet service: `sleep 60 &`, close the connection, and `ps` on the serial shell no longer shows it within 2 s; started by `start-stop-daemon`, it survives. Three boots per board with no canary, watchpoint or watchdog record, and a boot-stack margin of at least 844 B.

## Out of scope

- Every other command or format that differs from Linux: see the appendix.
- `fg`, `bg`, Ctrl-Z, process groups, `disown`, `trap`; background pipelines on a board without PSRAM; making `sh` leave its jobs behind (Q4).
- A kernel terminal layer; a larger child table; a finer placement of the job's two buffers.
- `start`, `stop`, `restart`, `services` and `init.yaml`.
- bspgen-generated files, `board.yaml`, `third_party/**`, `dependencies.lock`, the ABI.

## Risks

- **RAM on the boards without PSRAM.** 1.3 KB per job lands on the kernel heap just when WiFi starts. AC16 measures it. A script that must keep today's figure uses `start-stop-daemon`.
- **Exec pool.** The CardPuter's launcher + iconcache stage is already short (5480 B after LINUX-02), and the M5 Core had 1996 B to spare. AC12 bounds the growth.
- **A job waits for its reader.** Its output buffer holds 512 B, so a talkative job slows down when the shell is busy in a loop of built-ins or the terminal is slow, as on a slow Linux terminal. An app with a control loop must not print from it. `bala` runs its loop in a thread of its own.
- **Two copies of a daemon.** `wifi_daemon &` twice is no longer refused by the shell. Linux daemons refuse by themselves. The Builder checks `wifi_daemon`, `hostapd` and `dnsmasq` and reports any that does not.
- **Old copies on the card.** Typing a name now also reaches `/sd/apps`: a stale app may answer where `not found` did. `/bin` still wins.
- **Board scripts.** Job output and end reports now appear in the console log. Rules 3 and 4 of the rewrite, and AC11, cover it.
- **Kernel path.** `child_spawn_common` and `posix_spawnp` change: host tests cannot see a stack problem there (LEG-37).

## Open questions

- Q1 — When does this merge? (a) Right after LINUX-04. (b) After LINUX-04 and LINUX-02.
  Default: (b). `kill PID`, `killall` and `sleep` come from LINUX-02. With (a), the scripts would be written once for `kill NAME` and again for `killall`, and both specs edit `shell_cmds.c`.
- Q2 — What happens to jobs when their shell ends? (a) They end, as after a terminal hang-up. (b) They go on without output, as after `exit` in BusyBox ash.
  Default: (a). It needs no kernel change and leaves no invisible app holding RAM. `start-stop-daemon` covers the other need.
- Q3 — Which images carry `start-stop-daemon`? (a) Every profile with shell commands. (b) Profiles with a telnet service and the `*-full` ones; elsewhere it can be deployed to the card.
  Default: (b). `cardputer-release` is close to its flash limit, and on a serial shell `&` is enough: that shell only ends when it is told to.
- Q4 — On PSRAM boards, `sh` waits for the jobs of a script or a list before it ends. Fix it here?
  Default: no. It needs the kernel to hand children over to another parent. Keep it as a named deviation, with a ROADMAP row.

## Appendix for the owner: what still differs from Linux

Checked in the code of factory/linux-03 (e2b53c05), which contains LINUX-01, 02 and 04 and is not merged yet. "Reason" means the written reason that rule 4 of ADR 083 asks for.

**Commands**

| What | On Linux | Covered or parked | Reason written? |
| --- | --- | --- | --- |
| `klog` | `dmesg` | parked by LINUX-02; ADR 083 calls it "the next rename"; no spec | no |
| `services`, `start`, `stop`, `restart` | a service manager (`systemctl`, BusyBox `sv`) | parked by LINUX-02 and LINUX-03 | no; ADR 083 only says there is no single equivalent |
| `start NAME` | starts any service | not covered; it only restarts something stopped since boot | no |
| `gpio` | `gpioinfo`, `gpioget`, `gpioset` | parked by LINUX-02 and LINUX-04 | no |
| `i2c read`, `write`, `watch` | `i2cget`, `i2cset`; nothing for `watch` | parked by LINUX-02 | no |
| `battery` | `cat /sys/class/power_supply/battery/capacity`, which works | parked by LINUX-02 and LINUX-04 | no |
| `usbmode` | nothing equivalent | parked by LINUX-02 | no |
| `shot` | no standard tool | parked by LINUX-02 | no |
| `sd eject`, `remount`, `format` | `umount`, `mount`, `mkfs.vfat`, which exist | kept "for one release" by LINUX-04, **against your rule of no old names** | a note, not a reason |
| `sd info`, `sd check` | `df`, `fsck.vfat` | not covered | no |
| `reboot download` | nothing equivalent | kept by LINUX-02 | yes |
| `nano`, `ps`, `iw`, `ls -l`, `evtest`, `ping` details | small differences | LINUX-02 | yes |

**Services and configuration**

| What | On Linux | Covered or parked | Reason written? |
| --- | --- | --- | --- |
| `wifi_daemon`, `logd`, `telnet_shell` in `init.yaml` | the old name fails | LINUX-03 still starts the new service for one release, **although its own decision says "no alias"** | a note, not a reason |
| `init.yaml` | systemd units or `inittab` | allowed by ADR 083 | yes |
| `/sd/autoboot` | nothing equivalent | not covered | no |
| `battery_daemon` | closest is `upower` | parked by LINUX-03 | no |
| `kb_iomatrix` and its YAML | nothing equivalent | LINUX-03 | yes |
| `networking`, `hostapd`, `dnsmasq`, `ntpd`, `syslogd`, `telnetd`, `wpa_supplicant` details | subsets | NET-SVC-01, LINUX-03 | yes |

**Paths, devices and conventions**

| What | On Linux | Covered or parked | Reason written? |
| --- | --- | --- | --- |
| `/tmp/state` | `/run` | done by LINUX-03 | not needed |
| Logs in `/sd/var/log` only | `/var/log` | LINUX-03 | yes |
| `/tmp` has no real directories: `mkdir` does nothing | tmpfs has them | backlog only | no |
| `/board.info`, `/fwupd.pending`, scripts in `/etc` | `/etc/os-release`, `/var/lib`, `/usr/bin` | parked by LINUX-03 | no |
| `.dap` in file names | no suffix, an execute bit | not covered; you never type it, `ls` shows it | no |
| Crash statuses 125, 126, 127 | 139, 134 and so on; 126 and 127 mean "cannot run" and "not found" | not covered, so a crash looks like "not found" | no |
| `exit` with no number gives 0 | the status of the last command | noted by LINUX-01, no spec | no |
| `/dev/uart0`, `/dev/uart1` | `/dev/ttyS0`, `/dev/ttyS1` | not covered | no |
| `/dev/eth0` and its requests | sockets and `ethtool` | removal planned in the ROADMAP (ETH-DEV-REMOVAL) | temporary |
| `/dev/sdctl` | the block layer | LINUX-04 | yes |
| `/dev/shot0`, `/dev/logic0`, `/dev/raw80211`, `/dev/companionN` | various | not in the ADR 019 table | not there |
| Key codes with Linux names and other values | `KEY_ENTER` is 28 | ADR 019 (E2), "later", no spec | recorded, no date |
| Background lists, `fg`, `bg`, `sh` waiting for its jobs | full job control | this spec, section 5 | yes, with this spec |

**What stands out**
1. Ten commands still have no written reason: `klog`, `services`, `start`, `stop`, `restart`, `gpio`, `i2c`, `battery`, `usbmode` and `shot`. Each was passed on by one spec to a later one that does not exist. Part of `sd` is in the same case.
2. `docs/user/commands.md` says it lists every command and gives the reason when Linux has none. It lists none of those ten, nor `sd`.
3. Two old-name paths survive against your decision: the `init.yaml` service names and `sd eject|remount|format`.
4. Suggested next spec: `dmesg`, `gpioget`/`gpioset`/`gpioinfo` and `i2cget`/`i2cset`; removal of `battery` and of the three old `sd` verbs; Linux crash statuses; and a written reason for whatever stays.

## Orchestrator note (2026-12-23)
- Base: factory/linux-02 at 83501445 (ABI 20, contains LINUX-01 and LINUX-04). LINUX-02 and LINUX-04 are not merged yet: do not wait. The board runs AC14 to AC17 are the orchestrator's; never touch a serial port or a board.
- The only way to put a file back is to print the old content and redirect it into the file: `git show <rev>:<path> > <path>`. No other git command that rewrites the working tree, the index or a past commit, and no forced deletion: even a refused attempt ends the run. Repeat this in every brief to a Builder.
- Commit before the full pytest run, give it TMPDIR=/home/naej/repos/DuneOS.harness-wt/_tmp and more than 20 minutes: the PC is loaded.
- The user pages of the wiki are being reorganised on docs/readable-wiki, already written without `run`: change here only what must be true on this branch, in few words.
