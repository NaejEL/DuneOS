# SPEC — SCRIPT-04 (revision 4): SCRIPT-04 is a PSRAM-board capability; the script interpreter becomes `/bin/sh` there, concurrency without `fork()` lives there

Status: APPROVED (revision 4, orchestrator decision 2026-12-18 on the owner's per-board rule, recorded below; revision 3 is replaced; revision 2, owner delegated defaults 2026-12-18. Owner decision 2026-12-18: the resident shell must not grow; SCRIPT-04 goes into a separate `sh.dap`, loaded only when needed. Revision 1 was APPROVED with delegated defaults and is superseded.)
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/system/bin/sh/**, apps/system/usb_shell/**, apps/system/uart_shell/duneos.yaml, apps/system/telnet_shell/duneos.yaml, apps/system/jtag_shell/duneos.yaml, apps/user/g_shell/g_shell.c, apps/user/g_shell/duneos.yaml, profiles/*/profile.yaml, tools/dbt/rambudget.py, tools/dbt/tests/test_rambudget.py, tools/dbt/tests/test_shell_script04.py, tools/dbt/tests/test_shell_sh*.py, tests/host/test_shell_*.c, tests/host/Makefile, tests/host/.gitignore, .github/workflows/ci.yml, tests/board/script04.sh, docs/adr/037-shell-scripting.md, docs/adr/059-shell-spawn-and-wait.md, docs/adr/032-captured-output-streaming.md, docs/adr/<next free number>-*.md, docs/adr/README.md, docs/dev/kernel-internals.md, docs/user/shell-scripting.md, docs/user/running-apps.md, project/legacy-audit.md, ROADMAP.md, CHANGELOG.md, CLAUDE.md, specs/SPEC-script-04.md
Depends on: SCRIPT-01 (merged at `93e43421`), POSIX-05 / ADR 066 (one pid space, nested children, a child's stdout routed to its parent's), SHELL-SPAWN-01 / ADR 059, SHELL-ARGS-01 (the checked exec-args writer). The branch commit `7acca62a` (SCRIPT-04 inside `shell_core`) is the code this revision moves.
Delivered when: the host and build gates pass, the RAM gates of AC25 to AC28 pass with no new `known_shortfalls` entry, and the on-board checklist (AC31) passes on the M5Stack CardPuter (`cardputer-full`, CDC `usb_shell`) and the LilyGo T-Embed CC1101 (`t-embed-release`, `usb_shell`), recorded in ROADMAP §6. LEG-37 applies: a new app with new tasks and stacks, a resident stack that changes, and a link change on both boards.

## Revision 4 — SCRIPT-04 is a PSRAM-board capability (2026-12-18)

SCRIPT-04 (`&` jobs, `jobs`, `wait`, `$!`, `( list )`, the interpreter as `/bin/sh`) exists on boards with PSRAM. A board without PSRAM keeps the resident shells exactly as `origin/main` has them (the owner's per-board rule and the RAM priority; revision 3's hand-off on the CardPuter cost 1996 B of code and made S4 fail on three profiles, so it is gone).

1. **A board without PSRAM** (CardPuter, KinCony A16): the resident shells are the SCRIPT-01 build, `SHELL_OLD`: no hand-off code at all (no `shell_needs_sh`, no state files, no `sh` launch), no command words with a `/`, no `$!`. The `.dap` of `usb_shell`, `uart_shell`, `telnet_shell` and `g_shell` is byte-identical to `origin/main`'s (19508/10380, 19508/10376, 20364/10660, 23652/11280). SCRIPT-04 constructs keep `main`'s behaviour and wording (`shell: '&' must end a simple command (no pipe or redirection)`, no `( list )`). `sh` is not in their profiles; `stack_size` stays 11264.
2. **A board with PSRAM** (T-Embed, Guition): the thin runner of revision 2 and `sh` in the profiles (`apps_flash`). `usb_shell` takes `stack_size_psram` 6656 (dbt-only manifest field).
3. The board's fact is `DUNEOS_HAS_PSRAM` in the app-side `<duneos/board.h>` (boardgen, from `psram_size_mb`); no chip is named. There is one copy of every function (AC1): `shell_cmds.c` builds as `SHELL_SH` (`sh`), `SHELL_THIN` (the thin runner) or `SHELL_OLD` (the unchanged SCRIPT-01 shell), chosen at compile time by `shell_config.h`; every SCRIPT-04 difference in the shared sources sits behind `SHELL_OLD`.
4. `sh`'s heap stays under the pool it runs in: `PEAK_POOL_PSRAM` 24576 B (3/4 of the 32 KiB pool). Measured: typed SCRIPT-04 lines 1.3 to 2.2 KB; `script04.sh` 10.0 KB, `script01.sh` 10.4 KB, `selftest.sh` 8.4 KB, `script04.sh deep` 11.5 KB. The script buffer is sized to the file and the statement vector to the text. `sh` keeps `heap_size` 0.
5. **S4** applies where `sh` is in the profile, so only to the T-Embed profiles; it passes on all four. The CardPuter and KinCony profiles have no S4 row.

Acceptance criteria changed by this revision (the others stand as written, for the boards that ship `sh`):

- **AC2, AC3, AC4, AC5**: the thin runner only (`test_shell_handoff`). There is no full-runner classification.
- **AC7**: checked twice: `test_shell_script` runs the SCRIPT-01 assertions against `sh`, and `test_shell_script_full` runs them against the unchanged SCRIPT-01 build (the assertions that depend on `sh`'s subshell semantics are `SHELL_SH` only).
- **AC8, AC30**: `script04.sh [deep]` is a board check for a board with PSRAM.
- **AC22**: one ceiling, `PEAK_POOL_PSRAM`.
- **AC24**: on a board without PSRAM `usb_shell` is the `origin/main` file (19508 B exec, 10380 B data, stack 11264, bytes identical); the other shells likewise. On a board with PSRAM: exec <= 17460 B (15032 B measured on the T-Embed), data <= 10380 B (10144 B), stack 6656 B.
- **AC25** applies to the thin runner. **AC26**: `sh` exec 21000 B, data 5096 B. **AC27**: S4 on the T-Embed profiles, passing.
- **AC28**: `sh` is in `apps_flash` of the T-Embed profiles that start a shell (not the recovery profile), and in no profile of a board without PSRAM (`test_sh_ships_only_where_the_board_has_psram`).
- **AC29/AC31**: on the CardPuter the board checklist is `origin/main`'s SCRIPT-01 one (`script01.sh`, `selftest.sh`); AC31 as written is the T-Embed's. A new `test_a_board_without_psram_builds_the_shell_with_no_hand_off` holds the "no hand-off symbol" rule on the tracked source.

## Context

Base: `origin/main`. The shell sources are unchanged between `93e43421` and `origin/main` `7c042a59`; only `profiles/cardputer-full` and `t-embed-full` gained the `edit` app. The branch `factory/script-04` holds `7acca62a`. The rgkb index is fresh and the knowledge base has no note on the shell.

**Why revision 1 failed.**
- `7acca62a` built SCRIPT-04 into `shell_cmds.c`. That grew `usb_shell` exec on `m5stack-cardputer` from 19508 to 23248 B (+3740 against a +2048 ceiling) and data from 10380 to 10620 B (ADR 037 SCRIPT-04 addendum).
- Its deepest stack path is 10752 B, which is the ceiling exactly. The drain inside a foreground wait goes 96 B over it.
- The group parser (`shell_paren_end`, `shell_input_range`, `shell_stmt_next_to`, ~1.3 KB) and the job code (`shell_jobs.h`, `jobs_pump`, `jobs_show`, `cmd_wait`, `wait_job`, `job_*`, ~1.4 KB) are the cost.
- The owner ruled on 2026-12-18 that the resident shell must not grow. The code is to be **moved, not rewritten**.

**Measured by the Planner.**
- *Method:* `usb_shell.c` from `93e43421` and from `7acca62a`, compiled with dbt's `CFLAGS_COMMON` + `CFLAGS_XTENSA` and `-fstack-usage`, linked with `-r --gc-sections -T tools/dbt/toolchain/app_gc_xtensa.ld`, then read with `nm -S` / `size -A`.
- *Calibration:* the toolchain's own headers replaced the vendored libc, and `glob.c` is not linked, so `.text` reads 19108 B where dbt reports 19508. The branch delta reads +3756 B where dbt reported +3740, so per-function figures are reliable to tens of bytes. Literal pools are about 1062 B of the 19108.

| Group (origin/main, linked function bytes, literals excluded) | Functions | Bytes |
| --- | --- | --- |
| control flow | `ctrl_exec` 638, `ctrl_funcdef` 432, `ctrl_case` 293, `case_match` 182, `ctrl_for` 119, `block_delta` 94, `ctrl_seq_until` 94, `find_block_end` 40, `loop_stops` 37, `ctrl_run_range` 34 | 1963 |
| functions, parameters | `cmd_local` 199, `call_func` 141, `frame_push` 134, `frame_pop` 120, `put_params` 111, `param_get` 63, `func_unlink` 38, `func_find` 34 | 840 |
| script files, `source` | `script_load` 280, `script_exec` 182, `read_script` 129, `script_run` 117, `script_check` 83, `say_name` 31 | 822 |
| `$(...)` | `subst_append` 297, `read_capture` 97 | 394 |
| `$((...))` | `arith_factor` 281, `arith_term` 97, `arith_append` 92, `arith_expr` 60, `arith_skip` 49 | 579 |
| block runner | `run_script` 423 | 423 |
| **interpreter total** | | **5021** |
| completeness check (stays resident, Q3) | `shell_input_check` 486, `shell_case_in` 211, `shell_funcdef` 187, `shell_word_kind` 135, `shell_close_paren` 79 | 1098 |
| line editor and completion (resident only) | `shell_run` 1626, `complete_line` 874, `comp_scan_bin` 175, `shell_open_above_stdio` 103, `comp_add` 79, `sh_poll_ctrl_c` 74, `sh_read_byte` 62, `refresh_line` 61, `app_main` 52, `esc_byte` 20 (branch build) | 3215 |

**Estimates derived from those figures.** The Builder measures the real values (AC25, AC26).
- **Resident `usb_shell`**, stronger variant:
  - Removed: 19508 − ≈5300 (the interpreter and its share of literals) − ≈250 (the `dispatch` and `expand_dollar` branches of moved features).
  - Added: ≈ +900 (line classification, launching `sh` with the prompt's state, importing state back, command words with a `/`).
  - Result: **≈ 15.0 KB exec, ≈ −4.5 KB against origin/main** (±0.8 KB).
  - Data falls by a few hundred bytes of messages. `s_vars` (2592 B) stays, because variables stay at the prompt.
  - With no interpreter level left, the stack's deepest path is ≈ 4.0 to 4.4 KB: `shell_run` 592, `exec_line`, a runner, `run_andor`, `run_pipeline` 560, `dispatch`, `run_app` 1008, `run_app_path` 352, then ADR 059's 1200 B wait/write estimate. Today it is 10656 B.
- **`sh.dap`:**
  - Exec ≈ 20.5 KB: the branch's 21696 B of functions − the 3215 B line editor + ≈500 B of entry and state code + ≈1.1 KB of literals + ≈0.4 KB of `glob.c`.
  - Data ≈ 5 to 6 KB: no `s_history` 2048, no `s_comp` 2080, no `s_ahead` 260.
  - Its deepest path is the branch's 10848 B minus the `shell_run` + `exec_line` entry (624) plus `sh`'s entry (≈200 to 300): **≈ 10.5 KB, under the 10752 B ceiling** that the branch missed.
- **The weaker variant** (revision 1's Q2 b: only SCRIPT-04 in `sh`) still needs the whole interpreter inside `sh`, so `sh` is the same size. The resident keeps SCRIPT-01 and gains the hand-off, so it grows by ≈ +0.5 to +1 KB, which the owner's rule forbids. The stronger variant is the only one that meets "resident ≤ 0" (Q1).

**Exec pool on the CardPuter** (no PSRAM, 64 KiB pool, 4096 B margin).
- SDK-SLIM-01 recorded a `cardputer-full` S1 exec need of 37508 B, with `usb_shell` at its pre-SCRIPT-01 14668 B. Derived, not measured: about 42.3 KB on origin/main, and about 37.7 KB once the resident sheds about 4.5 KB.
- While a script runs, `sh` (≈20.5 KB) and its current child load beside that: about 27.8 KB is free, about 23.7 KB inside the margin.
- That leaves about 3 KB of exec for the child before the margin is breached. ROADMAP's RAM-GC-01 row records `settings` (20860 B) already refused beside the launcher and WiFi.
- `dbt system size` today models no "script running" scenario (`rambudget.scenarios`: S1, S2a/b, S3). This is the main risk of the design. AC27 adds the scenario and Q15 sets what happens when it fails.

**What the kernel already gives.** No kernel change is needed.
- `sh` is a spawned app's main task, so it may spawn children (`duneos_child_spawn_piped`, `-EPERM` only for a non-slot task).
- A child's default stdout reaches its parent's relay, up to the nearest shell that drains it (ADR 066).
- A child whose parent is reaped is stopped (ADR 059, POSIX-05 Q12). A Ctrl-C that stops `sh` therefore ends its children.
- A child's write-mode open of `/tmp/.exec_args` is not redirected (`duneos_child_args_open_path`, `child_table.c:223-232`). `sh` can therefore stage its own children's arguments while its own read of that name is served from `.exec_args.<pid>`.
- Limits: `DUNEOS_CHILD_PER_PARENT` 6 and `DUNEOS_CHILD_MAX` 8 (`child_table.h:23-24`). `sh` is one child of the resident shell, and `sh` plus six of its own children is 7 of the 8.
- The args file is line-based ("Args cannot contain newlines", `bin_args.h:23`). `duneos_bin_args` reads at most `DUNEOS_EXEC_ARGS_BUF_SIZE` 512 B. A typed block of up to 3071 B with newlines therefore needs `sh`'s own reader and an encoding.

**Path words today.**
- `run ./foo` resolves against the cwd with `.dap` appended (`shell_run_resolve`, `run_app`).
- A bare command word goes only through `bin_path` (`/bin`, `/sd/bin`). `./foo` therefore prints `command not found`.
- `bin_path("./ls")` would build `/bin/./ls.dap`. A word with a `/` must not take that path.
- The streaming decision (`shell_plain_word`, `shell_wait.h:81-95`) rejects `/`.
- A spawn refusal of any kind gives 126 and `NAME: cannot start (<strerror>)`, and the loader logs `not an ELF file` (`loader.c:328`).

**Consumers.** `shell_cmds.c` is `#include`d by `usb_shell`, `uart_shell`, `telnet_shell` and `jtag_shell` (through `shell_core.c`) and by `g_shell`. All five become line runners and hand interpreter lines to `sh`. `jtag_shell` and `g_shell` have no Ctrl-C (ADR 059). `apps/system/bin/` has 34 bins; `sh` is the 35th.

**ADR claims that become false.**
- ADR 037 "Alternatives considered" rejects "A separate `sh` scripting bin" (dispatcher duplication). This revision reverses that for the interpreter.
- ADR 037's SCRIPT-04 addendum and ADR 059's SCRIPT-04 addendum (both on the branch) describe jobs as children of the resident shell.

## Scope

1. **A new non-interactive interpreter app `sh`** (`apps/system/bin/sh/`, `/bin/sh.dap`).
   - It is built from the shared `apps/system/shell_core/` sources. The interpreter code is moved there, not copied or rewritten.
   - It holds everything SCRIPT-01 and SCRIPT-04 added: control flow, `case`, functions with `local`/`return`/`shift`, positional parameters, `$(...)`, `$((...))`, `break`/`continue`, script files by name and `source`, `( list )` subshells, `&` jobs with `jobs`/`wait`/`$!`, and the function-shadows-a-bin rule in streaming pipelines.
   - It also has everything the line runner has (pipelines, redirects, variables, globs, builtins, `run`).
   - Entry points: `sh FILE [ARGS]` and `sh -c TEXT`, plus an internal prompt mode used by the shells.
2. **The resident shells become line runners.**
   - **What they keep:** simple commands, pipelines (streaming and spool), redirects, variables and `$NAME` expansion, `$?`, globs, `;`, `&&`, `||`, `\` continuation, the interactive multi-line `> ` prompt for keyword blocks (Q3), the builtins `cd`, `pwd`, `echo`, `run`, `test`/`[`, `set`, `exit`, `help`, tab completion and history, and `cmd &` / `run -b` as the detached launch they are on origin/main.
   - **When they hand a line to `sh`:** any statement of a typed line (or block) needs the interpreter (AC2). The **whole** line goes to `sh` in prompt mode, with the prompt's variables, `$?` and cwd. Variables and cwd come back when it ends (Q4).
3. **Command words with a `/`**, at the prompt and in scripts, as a pipeline stage and with `&`. `./foo`, `../x/foo` and `/sd/apps/foo`, with or without `.dap`, run that app by path exactly as `run ./foo` does (cwd-relative, `.dap` appended when missing). A `.sh` word with a `/` stays a script path. This is the owner's addition of 2026-12-18.
4. **RAM.**
   - The resident `usb_shell` ends with less exec, data and stack than origin/main.
   - `sh` has its own ceilings.
   - `dbt system size` models a script running beside the boot set.
   - `sh` ships in the profiles that start a shell.
5. **Host tests** for both builds (line runner and `sh`), every SCRIPT-01 check kept, stack proofs for both, the board checklist, and docs: a new ADR, corrections to ADR 037 and 059, the user wiki, `help`, ROADMAP and CHANGELOG.

## Acceptance criteria

Conventions:
- "Host test X" means a target `X` in `tests/host/Makefile`, built from the shipped sources under `apps/system/shell_core/` and `apps/system/bin/sh/` (never a copy), listed in `TESTS`, with its binary in `tests/host/.gitignore`, and passing under `make -C tests/host test`.
- "Runner harness" is the shipped `shell_cmds.c` built as the resident shells build it. "sh harness" is the same sources built as `sh` builds them.
- Both harnesses use the existing stub machinery of `test_shell_script`: a sandbox filesystem, stub children with scripted pids, output and end times, `duneos_child_wait` returning `-ETIMEDOUT` until a child ends, recorded `duneos_child_spawn_piped` paths and argument files, recorded `duneos_child_stop` calls, the app-bounds `read()` rule counting `g_efault`, and a malloc stub counting live allocations and peak live bytes.
- Messages carried over from origin/main or from `7acca62a` keep their wording, including the `shell:` prefix in `sh` (Q19).

**Split and hand-off**

- [ ] **AC1 — One copy of the interpreter.**
  - `apps/system/bin/sh/duneos.yaml` exists: `name: sh`, `permissions: 96` (FS_READ + FS_WRITE), no `heap_size` or `heap_size: 0` (Q9), and `stack_size` per AC26.
  - A new pytest `tools/dbt/tests/test_shell_sh.py` reads the git index only and asserts that each of `ctrl_exec`, `ctrl_case`, `call_func`, `frame_push`, `script_exec`, `read_script`, `subst_append`, `arith_factor`, `run_subshell`, `sub_push`, `jobs_pump`, `cmd_wait`, `shell_paren_end` is defined exactly once across tracked `apps/**/*.c` and `apps/**/*.h`.
  - It also asserts that no file under `apps/system/bin/sh/` defines `run_pipeline`, `expand_words` or `dispatch` (it uses the shared ones).
- [ ] **AC2 — Line classification** (pure decision built from shipped source; new host test `test_shell_handoff`).
  - **Runner** (no `sh`):
    - `ls /bin`, `ls /bin | wc -l`, `echo hi > /tmp/o`, `x=1`, `x=1; echo $x`
    - `false || echo no && echo yes`, `[ -f /x ] && echo y`, `cd /tmp`, `ls *.txt`
    - `run ls`, `test_spawn child long &`, `./foo a`, `/sd/apps/foo.dap | wc -l`
    - `echo '$(x)'`, `echo "if"`, `echo for done`, `# comment`, the empty line
  - **`sh`, the whole line:**
    - `if true; then echo y; fi`, `for i in 1 2; do echo $i; done`, `while false; do :; done`, `case x in x) echo x;; esac`
    - `f() { echo a; }`, `x=$(ls)`, `echo "$(ls)"`, `echo $((1+2))`
    - `(cd /tmp; ls)`, `echo a; (echo b)`
    - `a & b`, `ls | wc -l &`, `ls > /tmp/o &`, `a & wait`, `jobs`, `wait`
    - `s.sh`, `./s.sh x`, `run s.sh`, `source f`, `. f`, `local x`, `shift`, `return`, `break`, `continue`
    - `cd /tmp; for i in 1; do :; done`
  - A keyword inside quotes, after `#`, or not in command position does not count.
- [ ] **AC3 — Starting `sh` from the prompt** (runner harness).
  - For an `sh` line, exactly one spawn is recorded, of `/bin/sh.dap` (or the first of `SHELL_RUN_DIRS` that holds it). Nothing of the line runs in the runner: no other spawn and no builtin output.
  - The `sh` harness, fed the recorded argument file, receives the line byte for byte. Checked with a three-line block holding a `#` comment line, a quoted `;`, a `case` item with `;;`, and a trailing `\`-joined line.
  - It also receives the runner's variables, `$?` and cwd: after `x='a b'; false` then `cd /tmp` then `for i in 1; do echo "$x $? $(pwd)"; done`, it prints `a b 1 /tmp`.
  - `$?` after the line is `sh`'s exit code.
  - `sh` absent everywhere: `sh: command not found`, `$?` 127.
  - Spawn refused: `sh: cannot start (<strerror>)`, 126.
  - Args write refused: SHELL-ARGS-01's `cannot pass arguments (...)` line, 126.
  - After each case, the runner's live-allocation count is back to its value before the line.
- [ ] **AC4 — State back to the prompt** (runner + `sh` harnesses chained).
  - After the prompt line `x=1; for i in a b; do x=$x$i; done; cd /tmp`, the next runner line `echo $x; pwd` prints `1ab` and `/tmp`.
  - After `y=$(echo hi)`, `echo $y` prints `hi`.
  - After `source /tmp/v.sh` (which sets `z=3` and `cd /sd`), `echo $z; pwd` prints `3` and `/sd`.
  - After `s.sh` (a script by name that sets `w=1` and `cd /tmp`), `set` does not list `w` and `pwd` is unchanged (Q5).
  - A variable table that comes back larger than `SH_MAXVARS` keeps the first `SH_MAXVARS` and changes nothing else.
  - When `sh` cannot write its state back (stubbed `/tmp` refusal), it prints one line naming the failure. The prompt's variables and cwd are unchanged, and `$?` is still the line's status.
  - After every case the sandbox `/tmp` holds no file the hand-off created, and `g_efault` is 0.
- [ ] **AC5 — Functions, `exit` and `( … )` at the prompt** (runner + `sh` harnesses).
  - `f() { echo a; }; f` prints `a`.
  - A line that only defines functions prints `sh: functions last for one line; put them in a script` (Q4). A later runner line `f` prints `f: command not found` and sets `$?` to 127.
  - `if true; then exit 4; fi` at the prompt sets `$?` to 4 and the runner keeps reading lines (Q18).
  - A one-line `(echo a; echo b)` prints `a` and `b`. A typed `( echo a` with no `)` is not *needs more* in the runner: it reaches `sh`, which prints its `syntax error: missing )` line with status 2 (Q16).
- [ ] **AC6 — `sh` entry points** (`sh` harness).
  - `sh FILE A B` runs FILE with `$1`=A and `$2`=B. FILE is found as SCRIPT-01 finds a script by name, or by path with a `/`.
  - `sh -c 'echo $#'` prints `0`.
  - `sh` alone and `sh -x` print a usage line and exit 2.
  - A missing FILE prints SCRIPT-01's `command not found` line and exits 127.
  - A FILE over 3071 B is refused as SCRIPT-01 refuses it.

**SCRIPT-01 compatibility**

- [ ] **AC7 — Every SCRIPT-01 assertion still holds.**
  - Every assertion of `tests/host/test_shell_script.c` at `93e43421` passes against the `sh` harness, except the prompt-only ones (the `shell_feed` cases, `help`, completion), which pass against the runner harness.
  - No assertion is deleted. The only edits allowed are those AC4 and AC5 make necessary (a function or variable that outlived a typed line or a script by name). Each one is listed in the PR description with the reason.
  - `test_shell_complete` passes unchanged for the cases of `93e43421`.
- [ ] **AC8 — The board scripts run through `sh`** (`sh` harness, reading the tracked files).
  - `script01.sh a 'b c'` prints `ALL PASS`, 14 `PASS ` lines, and `rc=0`.
  - `source selftest.sh` (`boards/m5stack-cardputer/etc/selftest.sh`) prints no `FAIL`.
  - `script04.sh` prints only `PASS` lines and exits 0.

**Jobs and subshells, inside `sh`** (revision 1's AC1 to AC14, moved)

- [ ] **AC9 — `&` parsing** (`test_shell_bg`).
  - **Runner:** origin/main's classification is kept. A trailing lone `&` on a simple command is the detached launch, and every assertion of `test_shell_bg` at `93e43421` still passes. A line that origin/main refused with `'&' must end a simple command` is classified *hand to `sh`* instead.
  - **`sh`:** `7acca62a`'s classification holds. `a & b` is two statements; `x & done` inside a loop puts `x` in the background on each turn. `&&`, `'&'`, `"x &"` and `\&` carry no marker. A pipeline with a builtin stage, with `&`, is *refused*.
- [ ] **AC10 — Job table.** `test_shell_jobs` from `7acca62a` passes unchanged. `SHELL_JOBS_MAX` (3) and `SHELL_JOB_TEXT_MAX` (40) stay `#define`s in `shell_jobs.h`.
- [ ] **AC11 — Launch, `$!`, report lines** (`sh` harness).
  - `ext &` spawns `ext` once and does not wait. `$?` is 0 and `$!` is its pid.
  - In prompt mode `[1] <pid>` is printed. In `sh FILE`, in `sh -c` and inside `$(...)`, it is not (Q20).
  - For `a | b &`, the job holds both pids and `$!` is `b`'s.
  - A spawn refusal prints `NAME: cannot start (...)` and gives 126; a missing command gives 127. Neither creates a job.
  - `run -b NAME` in `sh` calls the detached launch and creates no job.
- [ ] **AC12 — Refusals** (`sh` harness).
  - `echo x &`, `f &`, `s.sh &` and `( echo x ) &` print `shell: only an external command or pipeline can run in the background` and set `$?` to 1, with no spawn.
  - With 3 jobs live, a fourth `&` prints `shell: too many jobs`, sets 1, and spawns nothing.
- [ ] **AC13 — `jobs`, `wait`** (`sh` harness).
  - With two jobs live, `jobs` prints two `Running` lines.
  - `wait %1` returns job 1's scripted status (5). `wait $!` returns the last job's status.
  - `wait` with no argument returns 0 once all have ended, and `jobs` is then empty.
  - `wait 999` and `wait %9` print `wait: 999: no such job` (resp. `%9`) and set 127.
  - A pipeline job's status is its last stage's.
- [ ] **AC14 — Reaping and output** (`sh` harness).
  - A job's scripted 1500 B of output reaches `sh`'s output in full and in order: while `sh` waits for a foreground command, and while it is in `wait`.
  - A job still live when the text ends is waited for before `sh` exits, and its output and its `[N] Done` / `[N] Exit S` line (prompt mode) come before the exit (Q7).
  - A `> /tmp/o &` job writes `/tmp/o`, not the output.
  - After every job is reaped, the stub child table holds none of them and the live-allocation count is back to its value before the first `&`.
- [ ] **AC15 — Ctrl-C on an `sh` line** (runner harness, scripted console bytes).
  - A 0x03 while the runner waits for `sh` prints `^C` and sets `$?` to 130.
  - The recorded `duneos_child_stop` calls are exactly one, for `sh`'s pid. The kernel stops `sh`'s children when `sh` is reaped.
  - The bytes after the 0x03 are kept as type-ahead, as today.
- [ ] **AC16 — Subshell isolation** (`sh` harness; revision 1's AC9 to AC11).
  - `x=1; (x=2; echo $x); echo $x` prints `2 1`.
  - A variable or function first defined inside does not exist afterwards.
  - `(cd /tmp); pwd` prints the earlier cwd.
  - `f() { echo a; }; (f() { echo b; }; f); f` prints `b a`.
  - In a function called with `p q`, `(shift; echo $1); echo $1` prints `q p`.
  - `(true; false); echo $?` prints 1.
  - `(exit 3); echo $?` prints 3 and continues.
  - `(return 2)` in a function ends only the subshell, with 2.
  - `( (echo in) ) && echo ok` prints `in ok`.
  - `(echo a; ext b) > /tmp/o` writes both lines.
  - `(echo a; echo b) | wc -l` counts 2.
  - `x=$( (echo a) )` sets `a`.
  - `ext | (cat)` prints `shell: a subshell must be the first stage of a pipeline` and sets 1.
- [ ] **AC17 — Completeness, `sh` build** (`test_shell_complete`, `7acca62a`'s cases).
  - `(`, `( echo a`, `(if true; then` and `( for i in 1; do` are *needs more*. `( echo a )` is *complete*. `)` alone is a *syntax error*.
  - `case … a)`, `$(…)`, `$((…))` and `f() { :; }` are not subshells. Parentheses in quotes and comments are ignored. A subshell counts toward `SHELL_BLOCK_DEPTH_MAX`.
  - In the runner build, every case of `93e43421` keeps its result.
- [ ] **AC18 — Depth and heap of a subshell** (`sh` harness).
  - `( ( ( (echo x) ) ) )` prints `shell: nested too deep`, sets 1, and does not crash.
  - After any subshell, the live-allocation count is back to its earlier value.
  - A subshell assigning one variable adds at most 1024 B of peak live heap over the same statements without parentheses.
- [ ] **AC19 — A function shadows a bin in a pipeline** (`sh` harness). With `ls() { echo f; }`, `ls | wc -l` runs the function, spawns no `ls`, and counts 1. Without it, `ls | wc -l` still spawns both stages concurrently: the stub records the second spawn before the first ends.

**Command words with a `/`** (owner, 2026-12-18)

- [ ] **AC20 — Run by path** (runner harness and `sh` harness, the same cases in both; extends `test_shell_run_path` for the pure part).
  - With cwd `/sd/x`:
    - `./foo a` spawns `/sd/x/foo.dap` with argv `foo`-as-typed, `a`.
    - `../y/foo` spawns `/sd/y/foo.dap`.
    - `/sd/apps/foo` and `/sd/apps/foo.dap` spawn `/sd/apps/foo.dap`.
  - `./ls` never spawns `/bin/ls.dap`.
  - `./foo | wc -l` streams: both stages are spawned before the first ends.
  - `./nope` (absent) prints `./nope: cannot start (<strerror of ENOENT>)` and gives 126, exactly what `run ./nope` prints.
  - `./foo &` at the runner is the detached launch of `/sd/x/foo.dap` (as `run -b ./foo`); in `sh` it creates a job.
  - `./s.sh` is a script path (runner: handed to `sh`).
  - A bare `foo` is still never looked up in the cwd.

**Bounds, RAM, stack, ABI**

- [ ] **AC21 — App bounds.** Across every case of `test_shell_script`, `test_shell_handoff` and `test_shell_jobs` (both harnesses), `g_efault` stays 0. No new `read()` targets a heap buffer: not the runner's state import, not `sh`'s read of its arguments or its script.
- [ ] **AC22 — `sh`'s heap** (`sh` harness). Peak live heap stays at most 6144 B (the 8 KiB captured pool `sh` borrows with `heap_size` 0, less allocator overhead) for each of the three AC8 board scripts. Inputs: `script01.sh a 'b c'`, `source selftest.sh`, `script04.sh`, each run as `sh FILE`. Above it, the Builder reports the figure and does not raise a pool (Q9).
- [ ] **AC23 — Named limits** (`tools/dbt/tests/test_shell_script04.py`, rewritten, git index only):
  - (a) `SHELL_JOBS_MAX` and `SHELL_JOB_TEXT_MAX` are `#define`d in `shell_jobs.h`.
  - (b) `SHELL_JOBS_MAX + SHELL_STREAM_MAX − 1 ≤ DUNEOS_CHILD_PER_PARENT`, and `1 + DUNEOS_CHILD_PER_PARENT ≤ DUNEOS_CHILD_MAX` (`sh` plus its children), both read from `child_table.h`.
  - (c) `shell_core.c` holds no job hook (no `shell_jobs_idle`).
  - (d) The `help` text names `&`, `jobs`, `wait`, `$!`, `( ` and `sh`.
  - (e) The `usb_shell` manifest `stack_size`, when present, is ≤ 11264.
  - `test_shell_script01.py` passes unchanged.
- [ ] **AC24 — Resident cost**, the owner's rule.
  - Measured with `rambudget.read_app` as `python3 tools/dbt.py system size` prints it for `cardputer-full`, on `m5stack-cardputer`. Both figures (origin/main at the merge base, and the branch) go in the PR description.
  - `usb_shell` **exec ≤ 17460 B** (origin/main 19508 − 2048; expected ≈ 15.0 KB).
  - **Data ≤ 10380 B** (no growth), with `.data` + `.bss` not above origin/main's.
  - `usb_shell` stack per AC25.
  - exec + data + stack together is strictly below origin/main's.
  - `uart_shell`, `telnet_shell`, `jtag_shell` and `g_shell` exec and data are each not above their origin/main value.
  - If a ceiling is missed, the Builder reports the gap and what was tried instead of raising it.
- [ ] **AC25 — Resident stack (LEG-37).**
  - The new ADR gives the `-fstack-usage` / `-fcallgraph-info=su` frame sum of the runner's deepest path for the Xtensa `usb_shell` build (`cardputer-full`), in the SCRIPT-01 table form. It covers:
    - a typed line through a streaming pipeline;
    - the spool path through a builtin stage;
    - the `sh` launch with its state write;
    - the state import;
    - tab completion;
    - ADR 059's wait/write chain.
  - The call graph has no cycle through an interpreter level.
  - `usb_shell`'s stack is set per Q10: the dbt-computed value if `dbt build` sizes it (no recursion reported, and the manifest override removed), otherwise an override equal to the smallest multiple of 512 ≥ the sum + 2048. In both cases it is ≤ 11264.
  - The other shells' `stack_size` do not change.
- [ ] **AC26 — `sh`'s own RAM and stack (LEG-37).**
  - `sh` built for `m5stack-cardputer`: **exec ≤ 21504 B**, **data ≤ 7168 B**, `heap_size` 0.
  - `stack_size` ≤ 11264, with the frame-sum table in the new ADR for the deepest admissible path. That path is the same as SCRIPT-01's (two function or subshell levels, then a script by name, every text nesting `SHELL_BLOCK_DEPTH_MAX` blocks), ending in a foreground wait with the job drain, plus the `wait` builtin's path. Both are ≤ `stack_size` − 512.
- [ ] **AC27 — A script beside the boot set** (`tools/dbt/rambudget.py`, `tools/dbt/tests/test_rambudget.py`).
  - `scenarios()` gains, for every profile whose `apps_flash` or `apps_sd` holds `sh`, a gating scenario "S4 script (sh and one command beside the boot set)": the S1 services + `sh` + the profile's flash bin with the largest exec (Q15).
  - A unit test builds a profile in `tmp_path` and asserts the scenario's resident list. No build artefact is read (LEG-38).
  - `python3 tools/dbt.py system size` passes for `cardputer-default`, `cardputer-full`, `cardputer-net`, `cardputer-release`, `t-embed-release` and `t-embed-full`, with no new `known_shortfalls` entry. The PR description gives each S4 exec-pool and arena row.
- [ ] **AC28 — Profiles.**
  - `sh` is in `apps_flash` of every profile whose `init_flash` starts a shell, except the two recovery profiles (Q11).
  - `python3 tools/dbt.py system check` passes for each.
  - `test_full_profiles_ship_every_bin.py` and `test_full_profiles_ship_every_app.py` pass.
  - If `cardputer-release`'s flash margin refuses `sh`, the Builder moves it to that profile's `apps_sd` and reports the block counts. Margins are not changed.
- [ ] **AC29 — Build, gates, ABI.**
  - `python3 tools/dbt.py buildall` succeeds, `symcheck` included, for `sh` and the five shells.
  - `python3 tools/dbt.py test` passes.
  - `git diff origin/main --stat` shows no file under `kernel/`, `arch/`, `lib/`, `libdune/` or `sdk/`, and no bspgen-generated file.
  - `DUNEOS_ABI_VERSION` is unchanged. A manifest's `required_abi_version` rises only to an export the app newly imports.
  - `test_bin_args_need_fs_read.py` passes for `sh`.

**Board and docs**

- [ ] **AC30 — The board script.** `tests/board/script04.sh` is at most 3071 B and self-checking (`PASS`/`FAIL` per feature: subshells, `&`/`wait`/`$!`, `jobs`, path words). It ends with the AC26 deepest path, then `ps`.
- [ ] **AC31 — Headless board checklist** (serial console, recorded in ROADMAP §6; pre- or post-merge per the owner's merge policy).
  - **Setup.** CardPuter on `cardputer-full` with CDC `usb_shell`, launcher resident. T-Embed on `t-embed-release` with `usb_shell`. `test_spawn.dap` and `script04.sh` copied to `/sd/bin/` (MTP on the T-Embed), plus a copy of `test_spawn.dap` in `/sd/x/`. Note `free` and `ps` (`usb_shell` `stack_size`) first.
  - **Checks:**
    - (1) `if test 1 = 1; then echo y; fi` prints `y`. The prompt is back within 1000 ms of Enter, timed on the host capture.
    - (2) A three-line `for` typed at the prompt shows `> ` twice and runs on `done`.
    - (3) `x=1; for i in a b; do x=$x$i; done; cd /tmp`, then `echo $x; pwd`, prints `1ab` and `/tmp`. `y=$(ls /bin | wc -l)` then `echo $y` prints a number.
    - (4) `test_spawn child sleep & wait $!; echo $?` prints `[1] <pid>` and then `5`.
    - (5) `test_spawn child flood & wait` shows all 1500 bytes (byte count on the host capture), then `[1] Done …`.
    - (6) `test_spawn child sleep & test_spawn child sleep & test_spawn child sleep & test_spawn child sleep & wait` starts three, prints `shell: too many jobs` once, and `wait` returns 0.
    - (7) `test_spawn child long & test_spawn child long`, then Ctrl-C: `^C`, `$?` 130, and `ps` then shows neither `sh` nor `test_spawn`.
    - (8) `test_spawn child long &` prints `[bg] test_spawn` and the prompt returns. `ps` shows it, and `kill test_spawn` ends it (unchanged behaviour).
    - (9) `script04.sh` prints only `PASS` lines and `$?` is 0. In its closing `ps`, `sh`'s `stack_used` is < `stack_size` − 512. `source /sd/bin/selftest.sh` (copied there) and `script01.sh a 'b c'` still pass. `dbt shell run 'source /sd/bin/selftest.sh; echo rc=$?'` prints `rc=0` (see the AC31 result for the line that once timed out).
    - (10) `cd /sd/x; ./test_spawn child 3; echo $?` prints `3`. `/sd/x/test_spawn.dap child 4; echo $?` prints `4`. `./test_spawn child flood | wc -c` counts 1500.
    - (11) `f() { echo a; }` prints the one-line note, and the next line `f` gives 127.
    - (12) Rename `sh.dap` away (`mv /bin/sh.dap /bin/sh.off`, or the SD copy on an SD-only profile): `if true; then echo y; fi` prints `sh: command not found` with 127, and the prompt keeps working. Restore it.
    - (13) Copy a non-ELF file (a `.dr` image) to `/sd/x/junk.dap`. `run /sd/x/junk.dap` and `./junk` each print `junk…: cannot start (…)` (no new wording), `$?` is non-zero, the prompt is back, there is no reset, and `klog` has a `not an ELF file` line.
  - **Afterwards:**
    - `ps` shows `usb_shell` `stack_used` < `stack_size` − 1024, and no `sh` or `test_spawn`;
    - `ls /tmp` shows no `.exec_args.*` and no file the hand-off created;
    - `free` is within 1 KiB of the setup value;
    - `klog` has no `EFAULT`/`outside app` line, no `alloc failed: exec pool`, and no stack-overflow, watchpoint or task-watchdog report;
    - `test_crash` returns to the prompt.
  - **Manual, CardPuter only:** in `g_shell`, `for i in 1 2; do echo $i; done` prints `1 2`.
- **AC31 result, T-Embed `t-embed-full` (2026-12-18, CDC `usb_shell`, kernel and sysbin built from this branch, SD apps over MTP):** passed. Checks (1) to (13) behave as specified, with three notes. (1) `true` is not a command on DuneOS, so the check uses `if test 1 = 1`; the prompt is back in 0.1 s. (9) `dbt shell run 'source selftest.sh; echo rc=$?'` once stalled and was traced to the USB CDC receive buffer, not to the shell: with the tool's `; echo __DBT_<nonce>:$?` the typed line plus CRLF was exactly 64 bytes, a full-speed packet that a 512-byte `CONFIG_TINYUSB_CDC_EP_BUFSIZE` held back until more bytes came (the lines 37 and 39 characters long passed). `main` fixes it (BENCH-BUGS, `CONFIG_TINYUSB_CDC_EP_BUFSIZE=64` from bspgen); with it merged the line prints `=== done ===` and `rc=0` five times in five on the T-Embed. A different thing, by design: `source script01.sh; echo rc=$?` prints no `rc` because `script01.sh` ends with `exit`, which ends `sh` and the rest of the typed line, as `exit` in a sourced file does in POSIX; run it as `script01.sh; echo rc=$?`. (11) the one-line function note shows on a real tty (`dbt shell run` does not carry it). Numbers: `sh` stack 8064 (`script04.sh`) and 10032 (`deep`) of 11264; `usb_shell` stack 5232 of 6656; boot stack 1080 B free over three boots; `/tmp` holds only `state/stack` and `battery`; `INTERNAL` free is 233835 B, flat across repeated runs (1.4 KB under the post-boot value, no leak); klog has no `EFAULT`, `outside app`, `alloc failed`, stack-overflow, watchpoint or watchdog line, and one `not an ELF file` line; `test_crash` returns to the prompt. The CardPuter keeps `main`'s shell and has no run of its own.
- **Gap, not fixed here:** DuneOS has no `true` and no `false` command or builtin (`true: command not found`, 127), so the idiom `if true; then ...` and `while true; do ...` of every POSIX script fails. They are two-line builtins (`true` returns 0, `false` returns 1) or `bin` commands; worth adding as their own change, since `test 1 = 1` is the only portable spelling today.
- [ ] **AC32 — Docs, in the same change.**
  - **New ADR** (next free number at merge; Q12): the interpreter is the `sh` app, the resident shells are line runners. It records:
    - the classification rule;
    - the state passed in and out;
    - what is lost at the prompt (AC4, AC5, Q4 to Q7, Q16, Q18);
    - jobs as `sh`'s children, Ctrl-C;
    - the measured RAM (AC24, AC26, AC27) and both stack tables;
    - the reversal of ADR 037's "A separate `sh` scripting bin" alternative.
  - **ADR 037:** that alternative is annotated in the same edit. The branch's SCRIPT-04 addendum is rewritten to point to the new ADR (features and bounds kept; the "missed by 1692 B" paragraph replaced by the new figures). The "Non-goals" bullet stays correct.
  - **ADR 059:** the branch's SCRIPT-04 addendum is rewritten: jobs are `sh`'s children, the prompt has no jobs, and the 6-child budget is per `sh`.
  - **ADR 032 and `docs/dev/kernel-internals.md`:** their branch edits stay true or are corrected.
  - **`docs/user/shell-scripting.md` and `docs/user/running-apps.md`** describe:
    - `sh`, and what runs without it;
    - state at the prompt;
    - `&` at the prompt (detached) versus inside `sh` (a job);
    - `jobs`, `wait`, `$!`, `( … )`, and command words with a `/`.
  - `grep -rn "run -b\|33 commands\|34 " docs apps/system/shell_core CLAUDE.md` is reviewed in the PR and every stale claim is corrected (the CLAUDE.md bin count and structure line included).
  - `test_wiki_is_product_docs.py` passes.
  - ROADMAP SCRIPT-04 is `[~]` with its §6 row rewritten to AC31, and CHANGELOG has an entry.

## Out of scope

- Any kernel, loader, HAL, libdune, SDK or ABI change. That covers keeping the captured pool away from jobs, a "needs more input" exit code, shared code between `sh` and the shells, the 6/8 child limits, and an args format without the newline rule.
- `fg`, `bg`, Ctrl-Z, process groups, `kill %N`, `disown`, `nohup`, `trap`, `unset`, `export`.
- Jobs or functions that outlive one `sh` run. Background jobs at the prompt other than the detached `cmd &` / `run -b`. Interactive input to `sh` (it never reads the console).
- Changing `run -b NAME.sh`'s refusal. `run -b sh FILE` works as any detached app, with its output dropped, and needs no code.
- A subshell as a later pipeline stage, more than `SHELL_STREAM_MAX` (4) streaming stages, SIGPIPE.
- Lowering `uart_shell`, `telnet_shell`, `jtag_shell` or `g_shell` stacks (not board-run).
- A `sleep` bin. bspgen-generated files, `sdkconfig*`, any `init.yaml`, `ram_budget.yaml` capacities and `known_shortfalls`.
- SCRIPT-02 and SCRIPT-03.

## Risks

- **Exec pool on the CardPuter.**
  - By the Context's derivation, `sh` (≈20.5 KB) plus its current child leaves ≈3 KB of exec inside the 4096 B margin with the launcher resident. Beside `wifi_daemon` (where `settings`, 20860 B, is already refused) `sh` may not load at all.
  - AC27 makes this visible before the board. A failure blocks delivery under Q15's default.
  - Possible answers, each a separate decision: a slimmer `sh`, a non-gating S4 on no-PSRAM boards, or the owner's `known_shortfalls` entry.
- **Transient RAM per script.** Arena: about 17 KB (stack 11264 + data ≈6 KB) plus a slot (560 B) and a mailbox while `sh` runs. On origin/main a script cost nothing beyond its children.
- **Latency.** Every interpreter line loads ≈20 KB of code from flash. AC31 (1) bounds it at 1000 ms. A `for` loop typed at the prompt now feels slower than a plain command.
- **Captured pool.**
  - `sh` borrows the 8 KiB pool (Q9), so its children allocate from the kernel heap, where their leaks are not reclaimed. AC31's `free` check is taken afterwards and may miss a leak made during a long script.
  - `sh`'s own peak must stay under the pool (AC22), or a script that ran on origin/main gets `out of memory`.
- **Behaviour changes at the prompt** (AC4, AC5, Q4 to Q7, Q16, Q18), each documented:
  - a script by name no longer leaves variables behind;
  - functions do not persist past the line;
  - `exit` in a block no longer closes the console;
  - multi-line `(` is not accepted;
  - `cmd &` at the prompt and in `sh` mean different things.
- **State round trip.** Variables and a typed block of up to 3071 B travel through `/tmp`. On a board short of `/tmp` (SHELL-ARGS-01), an interpreter line can fail with 126 where origin/main ran it in-process. A state file that is not removed leaks `/tmp` RAM (AC4, AC31 checks).
- **Ctrl-C.** It stops `sh` as a stop request (ADR 060), and the grandchildren only when `sh` is reaped. A slow reap delays the prompt. `jtag_shell` and `g_shell` still have no Ctrl-C.
- **Output path.** A command run by `sh` writes through two 512 B relays (child to `sh`, `sh` to the shell), so throughput falls for big outputs in scripts.
- **LEG-37, twice.**
  - The resident's stack shrinks, and an under-estimated wait/write chain (ADR 059's 1200 B is an estimate) would overflow the console shell. Mitigations: the AC25 margin of 2048 B, the AC31 high-water check at `stack_size` − 1024, and the watchpoint.
  - `sh`'s path is ≈10.5 KB by estimate against 10752.
- **Child table.** `sh` plus six children is 7 of `DUNEOS_CHILD_MAX` 8. A command running in a second shell at the same time can push a stage to `-EMFILE` (126, visible).
- **Exec-args race.** `sh` and another shell both stage `/tmp/.exec_args`. This race exists today between two shells and becomes more likely with `sh`.
- **Flash.** A ≈20 KB-code `.dap` costs several sysbin blocks. `cardputer-release`'s margin was 0 blocks at POSIX-02 (26 free against a margin of 26). AC28 has the fallback.
- **Code moved, not rewritten.** The runner and `sh` builds share sources, so a macro that drops a feature from the runner can silently drop it from `sh` (or the reverse). AC7 runs every SCRIPT-01 case against `sh`, and AC2 runs the hand-off cases against the runner.

## Open questions

All are non-blocking. Each carries the default this spec is written against.

- Q1 — How much moves into `sh`: (a) the whole interpreter (SCRIPT-01 and SCRIPT-04); (b) only SCRIPT-04 (jobs, subshells), with SCRIPT-01 staying resident.
  Default: (a). (b) puts the same ≈20 KB interpreter in `sh` and still grows the resident by the hand-off. Only (a) meets "resident ≤ 0", by ≈ −4.5 KB of exec and a stack that loses its interpreter levels.
- Q2 — What decides the hand-off: (a) the whole line goes to `sh` when any statement needs it; (b) per statement, the runner running the plain ones.
  Default: (a). (b) would run `cd x; for …` half in each process, with the state seam in the middle of a line.
- Q3 — The runner's completeness check (`> ` for multi-line keyword blocks): (a) kept as on origin/main (1098 B plus helpers), without the group parser; (b) dropped, so blocks must be typed on one line.
  Default: (a). SCRIPT-01 just delivered it, and it costs no growth.
- Q4 — Functions defined at the prompt: (a) they last for the line, and a line that only defines functions prints a note; (b) refused at the prompt; (c) stored by the runner and replayed into every `sh` line.
  Default: (a). (c) adds resident bytes and a second function store. (b) refuses `f() {…}; f`, which works under (a).
- Q5 — A script run by name at the prompt: (a) leaves no variables or cwd behind (POSIX); (b) returns them as SCRIPT-01 did.
  Default: (a). `source` is the spelling that changes the caller, and (b) would make a by-name script and `source` the same thing.
- Q6 — `cmd &` at the prompt: (a) the detached launch, unchanged; (b) through `sh` as a job.
  Default: (a). `sh` would have to wait for the job before exiting (Q7), so (b) is not background at the prompt. (a) costs nothing.
- Q7 — Jobs still live when `sh`'s text ends: (a) `sh` waits for them, draining their output; (b) `sh` exits and the kernel stops them.
  Default: (a). (b) silently kills the work.
- Q8 — `test` / `[` in the runner (477 B): keep, or hand to `sh`.
  Default: keep. `[ -f x ] && echo y` is the commonest interactive condition and needs no state.
- Q9 — `sh`'s heap: (a) `heap_size` 0, borrowing the existing 8 KiB captured pool; (b) `heap_size` 8192, its own pool, leaving the captured pool to its children.
  Default: (a). It adds no RAM. AC22 bounds its peak. Its children's leaks on the kernel heap are the documented cost.
- Q10 — The resident `usb_shell` stack: (a) dbt-computed, or an override = proof + 2048, ≤ 11264; (b) kept at 11264.
  Default: (a). RAM is the owner's priority, and AC31 checks the high-water mark with a 1024 B margin.
- Q11 — Which profiles ship `sh`: (a) every profile that starts a shell, except recovery; (b) every profile; (c) only -full/-default, on SD elsewhere.
  Default: (a). Scripts must work with no SD card, and recovery keeps its minimal flash. AC28 covers `cardputer-release`'s margin.
- Q12 — Where the decision is recorded: (a) a new ADR plus corrections to 037 and 059; (b) addenda only.
  Default: (a). It reverses an alternative ADR 037 rejected and moves the shell's architecture.
- Q13 — `sh` missing: (a) the plain lookup result, `sh: command not found` (127); (b) a dedicated message.
  Default: (a). No new wording.
- Q14 — `SHELL_JOBS_MAX`: 2, 3 or 4.
  Default: 3, as in revision 1. 3 + 4 − 1 = 6 per `sh`, and `sh` + 6 = 7 ≤ 8 in the table.
- Q15 — The S4 scenario and its failure: (a) S1 + `sh` + the largest flash bin, gating, with a failure reported to the owner and no `known_shortfalls` entry added by the Builder; (b) with `ls`; (c) non-gating on no-PSRAM boards.
  Default: (a). It is the honest worst case, and the owner decides any shortfall.
- Q16 — A multi-line `( … )` typed at the prompt: (a) not recognised by the runner, `sh` reports the syntax error; (b) the runner carries the group parser (+1.3 KB).
  Default: (a). Groups work on one line, with `\` continuation and in files.
- Q17 — A command word with a `/` that does not exist: (a) `cannot start (…)` and 126, exactly as `run ./x`; (b) `command not found` and 127.
  Default: (a). It is the owner's "exactly like `run ./foo`".
- Q18 — `exit` inside a prompt line: (a) ends that line only; (b) closes the console shell, as origin/main did inside a block.
  Default: (a). `exit` alone on a runner line still closes the shell.
- Q19 — Message prefix inside `sh`: keep `shell:` (moved code), or rename to `sh:`.
  Default: keep. No rewording of tested strings. Only `sh`'s own new lines (usage, the function note, the state failure) say `sh:`.
- Q20 — `[N] PID` / `[N] Done`: printed in prompt mode only, or everywhere.
  Default: prompt mode only, as revision 1's Q10.
- Q21 — Ctrl-C inside `wait` or with jobs live: whole-line stop (`sh` and its children), or isolation of jobs.
  Default: whole-line stop. `sh` cannot read the console, and isolation would need the runner to know `sh`'s children.
- Q22 — Board test vehicle: `test_spawn` on `/sd/bin`, or a new `sleep` bin.
  Default: `test_spawn` (revision 1's Q17).
- Q23 — The captured pool held during a long job or script: accepted and documented, or a kernel spawn flag.
  Default: accepted, recorded in ROADMAP as a follow-up if the board run shows foreground leaks.
- Q24 — Should `jobs` / `wait` typed alone at the prompt be refused?
  Default: no. They go to `sh` like any interpreter word, print nothing and return 0, and the wiki says jobs live within one line or script.
- Q25 — Should `uart_shell`, `telnet_shell`, `jtag_shell` and `g_shell` get lowered stacks too?
  Default: no, not in this spec. They are not board-run; ROADMAP gets a follow-up row.
- Q26 — `sh` as a public interpreter for apps (`posix_spawnp("sh", …)`): document it, or keep it internal.
  Default: document `sh FILE` and `sh -c TEXT` in the user wiki. The prompt-mode option stays internal and undocumented.
