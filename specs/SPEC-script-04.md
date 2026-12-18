# SPEC — SCRIPT-04: concurrency without `fork()`: background jobs, `jobs`/`wait`, subshells, streaming pipelines

Status: APPROVED (owner delegated defaults, 2026-12-18)
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/user/g_shell/g_shell.c, apps/system/usb_shell/duneos.yaml, apps/system/uart_shell/duneos.yaml, apps/system/telnet_shell/duneos.yaml, apps/system/jtag_shell/duneos.yaml, apps/user/g_shell/duneos.yaml, tests/host/test_shell_*.c, tests/host/Makefile, tests/host/.gitignore, tools/dbt/tests/test_shell_script04*.py, boards/m5stack-cardputer/etc/script04.sh, docs/adr/037-shell-scripting.md, docs/adr/059-shell-spawn-and-wait.md, docs/adr/README.md, docs/user/shell-scripting.md, docs/user/running-apps.md, ROADMAP.md, CHANGELOG.md, specs/SPEC-script-04.md
Depends on: SCRIPT-01 (merged at `93e43421`; its T-Embed re-run and `g_shell` check are still open and do not block this), POSIX-05 (one pid space, merged; its board run is open and does not block this), SHELL-SPAWN-01 / ADR 059 (merged).
Delivered when: the host and build gates pass, and the on-board checklist (AC20) passes on the M5Stack CardPuter (`cardputer-full`, CDC `usb_shell`) and on the LilyGo T-Embed CC1101 (`t-embed-release`, `usb_shell`), with the results recorded in ROADMAP §6. This is a LEG-37 change: it adds tasks that run alongside the shell, and new interpreter levels on the shell's stack.

## Context

Base: `origin/main` at `93e43421` (merge of SCRIPT-01, #231). The local checkout is behind (`19681f79`), so everything below was read with `git show origin/main:`. The rgkb index is fresh. The knowledge base has no note on the shell (`mcp__rgkb__notes` "shell": 0 results).

- **ROADMAP item** (`ROADMAP.md:1057-1062`):
  - pipeline stages run as concurrent tasks joined by a small buffer;
  - `cmd &` launches without waiting, and `jobs`/`wait` track it;
  - `( … )` re-enters the interpreter on the sub-block instead of duplicating the process.

  LEG-37 applies. The roadmap already records that streaming was delivered by SHELL-SPAWN-01 for plain `/bin` pipelines of up to four stages, and that "the `/tmp` spool stays for mixed ones".
- **What already exists.**
  - **Streaming pipelines** (ADR 059). `run_pipeline` → `pipeline_streamable` (`shell_cmds.c:1358`) streams 2 to `SHELL_STREAM_MAX` (4) stages when every stage's command word is a plain `/bin` name (`shell_plain_word`, `shell_wait.h`), with `<` only on the first stage and `>` only on the last. Anything else goes through the serial `/tmp/.pipe*` spool. The stage pids live in a `stream_ctx_t` on `run_pipeline`'s stack, and a Ctrl-C stops all of them (`stream_stop_all`).
  - **A probable inconsistency.** `pipeline_streamable` checks `is_builtin` and `bin_path`, but not `func_find`. A function named like a bin (SCRIPT-01 AC7: "a function shadows … a `/bin` command") therefore looks streamable, and the bin would run instead of the function. This comes from reading the code; a host test must confirm it.
  - **`&` today** (SHELL-BG-01). `shell_amp_scan` (`shell_bg.h`) accepts only a trailing lone `&` on a simple command, and refuses `a | b &`, `a > f &` and `a & b`. `run_bg_stmt` → `run_app(1, …)` → `run_background` (`shell_cmds.c:380-410`) loads the image only to read its manifest name, refuses a name that is already running, writes the global `/tmp/.exec_args`, then calls `duneos_supervisor_launch`. The app is **detached**: it is not a child of the shell, the shell gets no pid, and its fd 1 output is dropped by the `/dev/shellpipe` owner filter. `$?` is 0. A script cannot run in the background (SCRIPT-01 AC17).
  - **Kernel primitives already exported** (no permission bit):
    - `duneos_child_spawn_piped`, `duneos_child_wait(pid, &code, sink, ctx, timeout_ms)` (returns `-ETIMEDOUT` after draining what the child wrote, so a timeout of 0 is a non-blocking poll; `supervisor.c:2807-2847`) and `duneos_child_stop`;
    - POSIX-05's `duneos_spawn` (file actions on fds 0 to 2, ABI 10).
  - **Kernel limits.** `DUNEOS_CHILD_PER_PARENT` 6 and `DUNEOS_CHILD_MAX` 8 (`child_table.h:23-24`). A shell child's stdout goes into a 512 B relay. `relay_put` blocks the child while the relay is full and its reader lives (`supervisor.c:2496-2513`), so a child the shell never drains stalls after 512 B. An exited child that is never waited for keeps its table record until its parent is reaped (ADR 066). A child whose parent is reaped is stopped (POSIX-05 Q12).
- **Heap.** A child with `heap_size == 0` takes the captured pool when it is free, and the kernel heap otherwise, where its leaks are not reclaimed (ADR 059 "Heap"; CLAUDE.md, the first Hard-Won Lesson). A long-running background job therefore holds the 8 KiB pool, and every later foreground command allocates from the kernel heap.
- **App bounds.** `usb_shell` declares no `heap_size`, so its `malloc` lands on the kernel heap, outside its slot. A `read()` into such a buffer fails with `EFAULT`. SCRIPT-01 hit exactly this with `$(...)` and fixed it in `10c576b0` (a stack chunk). The host harness models the rule: `test_shell_script.c:124-135` counts `g_efault`.
- **Stack** (ADR 037 SCRIPT-01 addendum).
  - `usb_shell` `stack_size` is 11264 B. The deepest admissible path sums to 10656 B, leaving 608 B.
  - That path ends through `run_bg_stmt` 640 B + `run_app` 1008 B + `run_app_path` 352 B, so the background path is part of today's worst case.
  - `SHELL_NEST_DEPTH_MAX` is 3 (`shell_wait.h`). `test_shell_script01.py` holds the stack ceilings: `usb_shell` ≤ 12288, `telnet_shell` ≤ 12288, no shell growing by more than 1024 B.
- **Resident RAM.** On the CardPuter (no PSRAM), shell code is resident RAM in the 64 KiB exec pool (`boards/m5stack-cardputer/ram_budget.yaml`, exec margin 4096).
  - SCRIPT-01 took `usb_shell` exec from 14668 to 19436 B against a +5120 B allowance (ADR 037 addendum).
  - After `10c576b0`, about 280 B of that allowance is left (reported by the orchestrator, not re-measured here).
  - Any SCRIPT-04 code therefore needs a ceiling of its own, decided now (Q2, Q3).
- **Board test vehicle.** There is no `sleep` bin (`apps/system/bin/` has 34 entries, none of them `sleep`). `apps/user/test_spawn` (POSIX-05) has child modes: `child sleep` (500 ms, then exit 5), `child long` (runs until stopped), `child flood` (1500 B to fd 1) and `child <code>`.
- **Consumers.** `shell_cmds.c` is included by `usb_shell`, `uart_shell`, `telnet_shell` and `jtag_shell` (through `shell_core.c`) and by `g_shell`. `jtag_shell` blocks in `read` and has no Ctrl-C. `g_shell` has its own loop and no Ctrl-C (ADR 059).
- **ADR 037 "Non-goals"** still says "Job control / background `&` / subshells. Need a process model DuneOS does not have". **ADR 059:25** says "SCRIPT-04's `jobs`, `wait` and subshells stay open". Both claims become false with this work.

## Scope

1. **Background jobs.**
   - `PIPELINE &` runs the pipeline as a job of the shell, made of the shell's own children (Q1). A single external command and a streamable pipeline both qualify, and an output redirect `> f` / `>> f` is allowed.
   - The shell does not wait. It prints `[N] PID` at the interactive top level (Q10), sets `$?` to 0 on launch, and sets `$!` to the pid of the job's last stage.
   - `&` also works as a list separator (`a & b`), inside blocks and functions too (Q12).
   - `run -b` keeps today's detached behaviour, for daemons.
2. **`jobs` and `wait` builtins.**
   - `jobs` lists the live and not-yet-reported jobs.
   - `wait`, `wait PID` and `wait %N` block until the job ends. Its status is that job's, from the last stage for a pipeline. With no argument it waits for every job and returns 0.
   - Finished jobs are reaped and reported before the next primary prompt.
   - At most `SHELL_JOBS_MAX` jobs exist at once (Q4).
3. **Background output** goes to the console. It is drained while the shell idles at the prompt and during foreground waits (Q5), so a job never stalls on the 512 B relay in the serial shells. A job redirected with `>` writes its file without involving the console.
4. **Isolation from the foreground.** Ctrl-C during a foreground wait, or at the prompt, does not stop a job. Ctrl-C during `wait` ends the wait with 130 and leaves the jobs running (Q11).
5. **Subshells `( list )`.**
   - The list runs in the shell's own task: one interpreter level of the shared `SHELL_NEST_DEPTH_MAX` budget (Q6).
   - Variables, cwd, positional parameters, `$#`, and the functions defined or redefined inside are restored when it ends (Q7). `exit [N]` inside it ends only the subshell.
   - It is allowed as a statement, with redirects, as the first stage of a pipeline (spool), inside `$(...)`, inside `&&`/`||`, and nested within the depth bound (Q8).
   - It takes part in the completeness check, so multi-line `(` … `)` shows the `> ` prompt.
6. **Streaming decisions.** A pipeline stage whose command word names a function never takes the streaming path. Mixed pipelines keep the spool, as the roadmap records.
7. **Refusals with messages.** `&` on a builtin, function, script or subshell (Q2), a job past `SHELL_JOBS_MAX`, and `wait` on an unknown job.
8. **Host tests, RAM and stack proof, the board checklist.** Docs: ADR 037 and ADR 059 addenda, the user wiki, `help`, ROADMAP and CHANGELOG.

## Acceptance criteria

Unless stated otherwise:

- "Host test X" means a target `X` in `tests/host/Makefile`, built from the shipped sources under `apps/system/shell_core/` (never a copy), and passing under `make -C tests/host test`.
- "Interpreter-level" checks run the shipped `shell_cmds.c` in the `test_shell_script` harness, extended:
  - stub children with scripted pids, scripted output and scripted end times;
  - `duneos_child_wait` returning `-ETIMEDOUT` until a child is marked ended;
  - `duneos_child_stop` calls recorded;
  - the app-bounds `read()` rule, counting `g_efault`;
  - live allocations and live heap bytes, counted by the malloc stub.

**Background jobs**

- [ ] **AC1 — `&` parsing** (host test `test_shell_bg`, extended; assertions that encode SHELL-BG-01 refusals now lifted are replaced, every other assertion is kept).
  - Background runs of the part before the `&`: `ls /bin &`, `ls /bin&`, `ls /bin | wc -l &` and `ls /bin > /tmp/o &`.
  - `a & b` gives two statements, the first in the background. `for i in 1 2; do x & done` puts `x` in the background on each turn.
  - `a && b`, `a || b`, `echo '&'`, `echo "x &"` and `echo \&` contain no background marker.
  - A pipeline whose stages cannot all stream, with `&` (`echo hi | wc &`), is classified *refused*.
- [ ] **AC2 — Job table** (new pure header `apps/system/shell_core/shell_jobs.h`, new host test `test_shell_jobs`, listed in `TESTS` with its binary in `tests/host/.gitignore`).
  - A job gets the lowest free number from 1. It is found by `%N` and by the pid of any of its stages.
  - Adding one past `SHELL_JOBS_MAX` fails and changes nothing.
  - A job's text is stored truncated to `SHELL_JOB_TEXT_MAX`.
  - The report lines are `[N] Done TEXT` for status 0 and `[N] Exit S TEXT` otherwise. `jobs` lines are `[N] PID Running TEXT` and `[N] PID Done|Exit S TEXT`.
  - `SHELL_JOBS_MAX` and `SHELL_JOB_TEXT_MAX` are `#define`s in that header.
- [ ] **AC3 — Launching** (interpreter-level, `test_shell_script`).
  - `ext &` at the top level spawns `ext` once and does not wait for it.
  - It prints `[1] <pid>` and sets `$?` to 0 and `$!` to that pid.
  - Inside a function or a by-name script, the `[N] PID` line is not printed. Inside `$(...)` the line is not part of the captured value.
  - A spawn refusal prints `NAME: cannot start (...)` and sets `$?` to 126. A missing command gives 127. Neither creates a job.
  - The job of `a | b &` holds both stage pids, and `$!` is `b`'s.
  - `run -b NAME` still calls the detached launch and creates no job.
- [ ] **AC4 — Refusals** (interpreter-level).
  - `echo x &`, `f &` (f a function), `NAME.sh &` and `( echo x ) &` print `shell: only an external command or pipeline can run in the background` and set `$?` to 1. Nothing is spawned.
  - With `SHELL_JOBS_MAX` jobs live, another `&` prints `shell: too many jobs` and sets `$?` to 1. Nothing is spawned.
- [ ] **AC5 — `jobs`, `wait`, `$!`** (interpreter-level).
  - With two jobs live, `jobs` prints two `Running` lines.
  - `wait %1` returns job 1's scripted status (e.g. 5), and `wait $!` returns the last job's status.
  - `wait` with no argument returns 0 after every job has ended, and leaves `jobs` empty.
  - `wait 999` and `wait %9` print `wait: 999: no such job` (resp. `%9`) and set `$?` to 127.
  - The status of a pipeline job is its last stage's.
- [ ] **AC6 — Reaping and reporting** (interpreter-level).
  - A job that ends while the shell idles is reaped, through `duneos_child_wait` returning 0 for each of its pids, before the next primary prompt. Its report line is printed once.
  - After it is reaped, the stub child table holds no record of it.
  - After every job is reaped, the live-allocation count equals its value before the first `&`.
- [ ] **AC7 — Background output** (interpreter-level).
  - A job's scripted output of 1500 B reaches the console sink in full and in order while the harness simulates the prompt idling with no input, before the job's report line.
  - The same holds while a foreground command is being waited for.
  - A job launched with `> /tmp/o &` delivers its output to `/tmp/o`, not to the console.
  - With no job live, the prompt loop makes no `duneos_child_wait` call and keeps its current read timeout (no new wake-ups).
- [ ] **AC8 — Ctrl-C isolation** (interpreter-level, scripted console bytes).
  - With job 1 live, a Ctrl-C during a foreground command stops only the foreground pids. The recorded `duneos_child_stop` calls do not include job 1's pids.
  - A Ctrl-C byte at the primary prompt stops no job.
  - A Ctrl-C during `wait` prints `^C`, sets `$?` to 130, stops no job, and `jobs` still lists the job as `Running`.

**Subshells**

- [ ] **AC9 — Isolation** (interpreter-level).
  - `x=1; (x=2; echo $x); echo $x` prints `2` then `1`.
  - A variable first created inside does not exist afterwards (`set` does not list it).
  - `(cd /tmp); pwd` prints the cwd from before.
  - `f() { echo a; }; (f() { echo b; }; f); f` prints `b` then `a`.
  - A function first defined inside does not exist afterwards.
  - In a function called with `p q`, `(shift; echo $1); echo $1` prints `q` then `p`.
- [ ] **AC10 — Status and `exit`** (interpreter-level).
  - `(true; false); echo $?` prints 1.
  - `(exit 3); echo $?` prints 3, and the shell (or the enclosing script) continues.
  - `(return 2)` inside a function ends only the subshell, with 2.
  - `( (echo in) ) && echo ok` prints `in` then `ok`.
- [ ] **AC11 — Placement** (interpreter-level).
  - `(echo a; ext b) > /tmp/o` writes both lines to `/tmp/o`.
  - `(echo a; echo b) | wc -l` counts 2 through the spool.
  - `x=$( (echo a) )` sets `x` to `a`.
  - `ext | (cat)` prints `shell: a subshell must be the first stage of a pipeline` and sets `$?` to 1.
- [ ] **AC12 — Completeness** (host test `test_shell_complete`, extended).
  - `(`, `( echo a`, `(if true; then` and `( for i in 1; do` are *needs more*. `( echo a )` and `(echo a)` are *complete*.
  - `)` alone is a *syntax error*.
  - `case x in a) echo ;; esac`, `$(echo a)`, `$((1+2))` and `f() { :; }` are not counted as subshells.
  - A subshell nested with each existing block kind, in both orders, classifies correctly.
  - Parentheses inside quotes and comments are ignored.
  - A subshell counts toward `SHELL_BLOCK_DEPTH_MAX`.
- [ ] **AC13 — Depth and RAM of a subshell** (interpreter-level, `test_shell_wait` / `test_shell_script`).
  - A subshell opens one level of `SHELL_NEST_DEPTH_MAX`: `( ( ( (echo x) ) ) )` at the top level prints `shell: nested too deep`, sets `$?` to 1, and does not crash.
  - After any subshell ends, the live-allocation count equals its value before.
  - A subshell that assigns one variable adds at most 1024 B of peak live heap over the same statements run without parentheses. It does not copy the variable table: `SH_MAXVARS × (SH_VARNAME + SH_VARVAL)` is 2592 B.

**Streaming**

- [ ] **AC14 — A function shadows a bin in a pipeline too** (interpreter-level).
  - With `ls() { echo f; }`, `ls | wc -l` runs the function, spawns no `ls`, and counts 1.
  - Without the function, `ls | wc -l` still spawns both stages concurrently (the stub records the second spawn before the first ends).

**Bounds, memory, stack, ABI**

- [ ] **AC15 — App bounds.** Across every `test_shell_script` and `test_shell_jobs` case added by this work, `g_efault` stays 0: no new `read()` targets a heap buffer.
- [ ] **AC16 — Named limits and the ceilings test.** A new pytest `tools/dbt/tests/test_shell_script04.py`, reading tracked files from the git index only, asserts:
  - (a) `SHELL_JOBS_MAX` and `SHELL_JOB_TEXT_MAX` are `#define`d in `apps/system/shell_core/shell_jobs.h`;
  - (b) `SHELL_JOBS_MAX` + `SHELL_STREAM_MAX` − 1 ≤ 6, the value of `DUNEOS_CHILD_PER_PARENT` read from `kernel/duneos_kernel/include/duneos/child_table.h`. This keeps the limit reachable before the kernel's `-EBUSY` with one live foreground pipeline. It holds with Q4's default of 3 (3 + 4 − 1 = 6);
  - (c) the `usb_shell` manifest `stack_size` is still 11264;
  - (d) `cmd_help`'s text in `shell_cmds.c` names `jobs`, `wait`, `&`, `$!` and `( `.

  `test_shell_script01.py` keeps passing unchanged.
- [ ] **AC17 — Stack (LEG-37).**
  - The ADR 037 SCRIPT-04 addendum gives the `-fstack-usage` / `-fcallgraph-info=su` frame sum of the deepest admissible path for the Xtensa `usb_shell` build (`cardputer-full`), in the same table form as the SCRIPT-01 addendum. The path includes a subshell level, the background launch path, the `wait` builtin, and the job-output drain inside a foreground wait at full depth.
  - That sum is ≤ 10752 B (`stack_size` 11264 − 512).
  - A second row gives the prompt-time drain path (from `shell_run` through the sink to the write chain). It too is ≤ 10752 B.
  - No shell manifest `stack_size` changes.
- [ ] **AC18 — Resident cost** of `usb_shell` built for `m5stack-cardputer`, read with `rambudget.read_app` as printed by `python3 tools/dbt.py system size` for `cardputer-full`. The figures for `origin/main` and for the branch go in the PR description:
  - exec grows by at most **2048 B**;
  - data grows by at most **256 B**, of which `.data` + `.bss` grow by at most **32 B** (the job table lives on the heap while a job exists, or within those 32 B);
  - `dbt system size` passes for `cardputer-default`, `cardputer-full`, `cardputer-net`, `cardputer-release` and `t-embed-release` with no new `known_shortfalls` entry;
  - `dbt system check` passes for `cardputer-release`.

  If a ceiling is missed, the Builder reports the gap and the offsets tried instead of raising it (Q3).
- [ ] **AC19 — Build, gates, ABI.**
  - `python3 tools/dbt.py buildall` succeeds, including `symcheck`, for all five shells.
  - `python3 tools/dbt.py test` passes.
  - `git diff origin/main --stat` shows no file under `kernel/`, `arch/`, `lib/`, `libdune/` or `sdk/`, and no bspgen-generated file.
  - `DUNEOS_ABI_VERSION` in `abi.h` is unchanged. A shell manifest's `required_abi_version` may rise only to the ABI of an export the shell newly imports.

**On the board and docs**

- [ ] **AC20 — Headless board checklist** (over the serial console, recorded in ROADMAP §6; pre- or post-merge per the owner's merge policy).
  - **Setup.**
    - CardPuter on `cardputer-full` with CDC `usb_shell`. T-Embed on `t-embed-release` with `usb_shell`.
    - `test_spawn.dap` copied to `/sd/bin/` (MTP on the T-Embed).
    - A new `boards/m5stack-cardputer/etc/script04.sh` of at most 3071 B is copied to `/sd/bin/`. It is self-checking and prints `PASS`/`FAIL` per subshell and `&`/`wait` feature.
    - `free` is noted before the checks.
  - **Checks:**
    - (1) `test_spawn child sleep &` prints `[1] <pid>`, and the prompt returns within 1 s. `jobs` shows it `Running`. `wait $!` sets `$?` to 5.
    - (2) `test_spawn child flood &`, then no input. The console shows all 1500 bytes (byte count on the host capture) followed by `[1] Done …` before the next prompt.
    - (3) One line with four `test_spawn child sleep &`: three start and the fourth prints `shell: too many jobs`. `wait` returns 0 and `jobs` is then empty.
    - (4) `test_spawn child long &`, then a foreground `test_spawn child long`, then Ctrl-C. `^C` appears and `$?` is 130. `jobs` still shows job 1 `Running`. `kill test_spawn` ends it, and `[1] Exit 143 …` is printed.
    - (5) `ls /bin | wc -l &` prints the count and `[1] Done`. `ls /bin > /tmp/j & wait; wc -l /tmp/j` counts at least 1 line.
    - (6) `x=1; (x=2; cd /tmp; echo $x); echo $x; pwd` prints `2`, `1` and the earlier cwd. A multi-line `(` block shows `> ` and runs on its `)`.
    - (7) `script04.sh` prints only `PASS` lines and `$?` is 0. `selftest.sh` and `script01.sh a 'b c'` still pass.
  - **Afterwards:**
    - `ps` shows `usb_shell` `stack_used` < `stack_size` − 512, and no `test_spawn`;
    - `ls /tmp` shows no `.exec_args.*`;
    - `free` is within 1 KiB of the value noted at setup;
    - `klog` has no `EFAULT`/`outside app` line and no stack-overflow, watchpoint or task-watchdog report;
    - `test_crash` returns to the prompt.
  - **Manual, CardPuter only:** `ls /bin &` in `g_shell` shows its output and `[1] Done`.
- [ ] **AC21 — Docs, in the same change.**
  - `docs/adr/037-shell-scripting.md` gains a dated SCRIPT-04 addendum with:
    - the features;
    - the deviations (no `&` on in-shell constructs; a subshell is not concurrent; only a first-stage subshell in a pipeline; no `fg`/`bg`/`kill %N`);
    - the bounds by macro name and value;
    - the AC17 sums.
  - The "Non-goals: Job control / background `&` / subshells" bullet is corrected in the same edit.
  - `docs/adr/059-shell-spawn-and-wait.md` gains an addendum: jobs are shell children, the output drain, and the 6-child budget. Its "SCRIPT-04's `jobs`, `wait` and subshells stay open" sentence is corrected.
  - `docs/user/shell-scripting.md` and `docs/user/running-apps.md` describe `&`, `jobs`, `wait`, `$!` and `( … )`, and the difference between `&` and `run -b`. Every place that says `&` is the same as `run -b` is corrected: `grep -rn "run -b" docs apps/system/shell_core` is reviewed in the PR.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes.
  - ROADMAP SCRIPT-04 is set to `[~]` with its §6 row, and `CHANGELOG.md` has an entry.

## Out of scope

- `fg`, `bg`, Ctrl-Z, process groups, `kill %N` / `kill PID` builtins, `disown`, `nohup`, and `trap` (Q9).
- Concurrent execution of in-shell constructs: builtins, functions, by-name scripts or subshells in the background, or as streaming pipeline stages. A `/bin/sh` interpreter `.dap` that would allow it is a follow-up, not this spec (Q2).
- A subshell as a later pipeline stage, streaming pipelines past `SHELL_STREAM_MAX` (4), and SIGPIPE behaviour.
- Any kernel, loader, HAL, libdune, SDK or ABI change. This includes keeping the captured pool away from background jobs (Q13) and the 6-child limit.
- Changes to `run -b` behaviour, to `/bin/kill`, and to the `iw` hint.
- A new `sleep` bin (Q17).
- bspgen-generated files, `sdkconfig*`, and any `init.yaml`.
- SCRIPT-02 and SCRIPT-03.

## Risks

- **LEG-37 stack.**
  - Today's margin is 608 B, and the deepest path already runs through the background launch (`run_bg_stmt` 640 B, `run_app` 1008 B).
  - A subshell level with a frame bigger than a function level, a `wait` loop with locals, or polling jobs inside the foreground wait adds frames at full depth. Any of these overflows silently into the adjacent heap.
  - AC17 requires the summed proof, AC20 the high-water mark. `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed.
- **Resident RAM.**
  - About 280 B of SCRIPT-01's exec allowance is left. The new code must fit AC18's +2048 B on its own, and it competes with the exec pool's 4096 B margin in every CardPuter profile.
  - Help strings and messages are data.
  - Background jobs cost a slot (560 B, permanent at a new peak), a mailbox, a stack and their bin's exec, alongside the resident services and WiFi (55 KiB floor).
- **Captured pool held by a job.** A long job (`test_spawn child long &`) holds the 8 KiB pool, so every foreground command meanwhile allocates from the kernel heap, where its leaks are not reclaimed. AC20's `free` check is taken after the jobs end and may not reveal a leak made during one. This is documented, not fixed (Q13).
- **Relay stall.** Where nothing drains a job (`jtag_shell` blocks in `read`; `g_shell` between its own loop's turns), a job that writes more than 512 B blocks until the next line is entered. This is documented in the wiki.
- **Interleaving.** Job output printed while a line is being typed must leave the edit buffer intact and redraw it. A bug there corrupts the typed command, which AC20 (2) and (4) exercise.
- **Parser interactions.**
  - `)` in `case` items, `$(`/`$((`, `name()`, and `&` versus `&&` in the splitter must not change existing scripts. `selftest.sh` and `script01.sh` are re-run in AC20 (7).
  - Lifting SHELL-BG-01's `a | b &` / `a > f &` refusals changes `test_shell_bg` assertions. Only those may change.
- **Child budget.** Jobs and the foreground pipeline share `DUNEOS_CHILD_PER_PARENT` 6. A 4-stage foreground pipeline with three jobs live is the edge, and AC16 (b) keeps it reachable. A `$(...)` stage spawning during it can still get `-EBUSY` (126, visible).
- **Stopped with the shell.** A job of `g_shell`, or of a shell that crashes, is stopped when the shell's slot is reaped (POSIX-05 Q12). A user who wants a survivor must use `run -b`.
- **Host stubs.** The interpreter-level tests stub the children and the console. A stub that hides the relay's blocking or the drain timing passes on the host and fails on the board, which AC20 covers.
- **Five consumers.** `uart_shell`, `telnet_shell`, `jtag_shell` and `g_shell` get the code but are not all board-run.

## Open questions

All are non-blocking; each carries the default the spec is written against.

- Q1 — What `&` launches: (a) a job made of the shell's own children (pid, `wait`, output on the console, stopped with the shell); (b) today's detached launch, with `jobs` only listing names; (c) both, chosen by a flag.
  Default: (a), with `run -b` keeping the detached launch. `waitpid`/`duneos_child_wait` only reach the caller's children, so (b) cannot give `wait` a status, and daemons keep a spelling of their own.
- Q2 — Where the new code lives: (a) in `shell_core` (resident), under AC18's ceilings, with `&` refused on in-shell constructs; (b) a new non-interactive `/bin/sh.dap`, spawned for `( … ) &`, `f &`, `NAME.sh &` and builtin pipeline stages (real concurrency, but about the interpreter's size in exec plus an 11 KiB stack per instance while it runs, and the shell's variables and functions would have to be passed to it); (c) (a) now, (b) as a follow-up item.
  Default: (c). `jobs`/`wait` must be in the shell, because children belong to the parent task. (b) costs the most RAM exactly where the CardPuter has least, and none of this spec's checks need it.
- Q3 — `usb_shell` resident ceilings: (a) exec +2048 B, data +256 B, `.data`/`.bss` +32 B, stack unchanged; (b) exec +1024 B with mandatory offsets (e.g. folding the `&` path into the pipeline path, which also shortens the deepest stack path); (c) zero net exec growth.
  Default: (a), measured against `origin/main` at the PR's merge base. If it is missed, the Builder reports the gap instead of raising it, as SCRIPT-01 Q9 did.
- Q4 — `SHELL_JOBS_MAX`: 2, 3 or 4.
  Default: 3. With a 4-stage foreground pipeline that makes exactly `DUNEOS_CHILD_PER_PARENT` 6, and it bounds what jobs can take from the CardPuter's RAM.
- Q5 — Where background output goes: (a) the console, drained at the prompt and during foreground waits; (b) dropped unless redirected; (c) blocked until `wait`.
  Default: (a). (b) needs a route the shell does not set today, and (c) stalls every job after 512 B. `> /dev/null &` silences a job.
- Q6 — The subshell model: (a) in-task re-entry, one nesting level, with only changed state saved and restored; (b) a full snapshot of the variable table (2592 B transient); (c) a spawned interpreter (Q2 b).
  Default: (a), which is the roadmap's own wording and keeps the stack bound unchanged. AC13 caps the heap at 1024 B.
- Q7 — What a subshell restores: variables, cwd, positional parameters and functions defined inside; or variables only.
  Default: all four, which is what a user expects from `( … )`. `$?` flows out as the subshell's status.
- Q8 — A subshell inside a pipeline: (a) first stage only, through the spool, refused elsewhere; (b) any stage, with input not forwarded (what a function stage silently does today); (c) refused in every pipeline.
  Default: (a). (b) loses data silently, and (c) refuses the common `(a; b) | grep` case.
- Q9 — A `kill %N` builtin, or `fg`/`bg`.
  Default: neither. `/bin/kill NAME` already stops a job (143, AC20 check 4). A builtin named `kill` would shadow the bin and cost exec.
- Q10 — When `[N] PID` and `[N] Done` are printed: interactive top level only, or everywhere.
  Default: interactive top level only, as `sh` does, so `$(...)` captures and script output stay clean.
- Q11 — Ctrl-C during `wait`: (a) ends the wait with 130 and the jobs survive; (b) also stops the waited jobs.
  Default: (a). Jobs are not in the foreground, as in `sh`.
- Q12 — `&` as a list separator (`a & b`, `x & done`).
  Default: supported. It is the POSIX form of "start several, then `wait`", and the splitter already has the lone-`&` scan.
- Q13 — The captured pool taken by a long job: (a) accepted and documented; (b) a kernel change so a job never takes the pool (a spawn flag; this spec's no-kernel rule is lifted).
  Default: (a), with (b) recorded in ROADMAP as a follow-up if the board run shows foreground leaks during a job.
- Q14 — Jobs when the shell's slot ends (`g_shell` exit, a shell crash): stopped by the kernel, or re-parented to pid 1.
  Default: stopped, which is POSIX-05's decision. It is documented in the wiki.
- Q15 — Where the decisions are recorded: (a) addenda to ADR 037 (syntax) and ADR 059 (jobs as children); (b) a new ADR.
  Default: (a). No new architectural decision is taken; this extends those two.
- Q16 — Fix the function-shadowing gap in the streaming decision here (AC14), or leave it to a separate fix.
  Default: here. SCRIPT-01 AC7's contract does not hold in a streaming pipeline, and the decision function is being touched anyway.
- Q17 — The board test vehicle: (a) `test_spawn` copied to `/sd/bin`; (b) a new `/bin/sleep`.
  Default: (a). It already has `sleep`, `long` and `flood` child modes. A `sleep` bin costs flash blocks in `cardputer-release`, whose margin is small, and is a separate need.
- Q18 — Should the `[N] Done` report and the job output also reach `jtag_shell` and `g_shell` while they are idle?
  Default: no. Both block outside the shared poll loop, so they drain only at each prompt and during foreground waits. This is documented as a limitation; changing their readers is out of scope.
