# ADR 074 — The script interpreter is a bin: `/bin/sh`, and the resident shells are line runners

**Status:** Proposed · 2026-12-18 — accepted once the headless board runs of `specs/SPEC-script-04.md` (AC31) pass on the CardPuter and the T-Embed CC1101.

## Context

[037](037-shell-scripting.md) put the interpreter in `shell_core/shell_cmds.c`, which every resident shell (`usb_shell`, `uart_shell`, `telnet_shell`, `jtag_shell`, `g_shell`) `#include`s. SCRIPT-04's first revision added `&`, `jobs`, `wait` and subshells to that file: `usb_shell` grew from 19508 B to 23248 B of code, and the CardPuter's boot set pays that in the exec pool for every resident shell, whether or not anything scripts. RAM is the project's scarcest resource; a typed line is almost never a script.

## Decision

- **One interpreter, one more app.** `apps/system/bin/sh/` builds `shell_cmds.c` with `SHELL_INTERP` defined: variables, `$(...)`, arithmetic, `if`/`for`/`while`/`case`, functions, `local`/`shift`/`return`, `source`, scripts by name, `( list )`, `&`, `jobs`, `wait`, `$!`. The resident shells build the same file without it, as **line runners**: tokenise, expand `$VAR`, globs and redirections, run builtins and `/bin` commands, pipelines of up to four stages, `cmd &` on a simple external command, `run [-b]`. There is one copy of each interpreter function (`test_shell_sh.py`).
- **A line that needs the interpreter is handed to `sh`.** `shell_needs_sh()` (`shell_handoff.h`, a pure scan: quotes and comments aware) says so for a `$(`, an unquoted `(` or `)`, a keyword or interpreter builtin at command position (`if`, `for`, `while`, `case`, `{`, `source`, `.`, `local`, `shift`, `return`, `break`, `continue`, `jobs`, `wait`), a word ending in `.sh` (also behind `run` or `run -b`) and a `&` that is not the trailing `&` of one simple command. The runner starts `/bin/sh -p IN OUT` as one foreground child (ADR 059), so Ctrl-C stops it with `duneos_child_stop` and `$?` is 130.
- **The state travels through `/tmp`.** The runner writes `/tmp/.sh_in.<pid>` (the working directory, the variables, `$?`, the text, byte for byte, up to 3071 B) and `sh` writes `/tmp/.sh_out.<pid>` (the cwd, the variables, its exit code) before it exits. The runner reads it back with a streaming parser (a 128 B stack chunk; `read()` must not target a heap buffer, SCRIPT-01 lesson), removes both files, and its `$?` is `sh`'s exit code. A refused spawn, a missing `sh` (127) or a state that cannot be written (126) prints one line and leaves the prompt's state alone.
- **What a line leaves behind.** Variables a line sets and the directory it changes to persist (they come back). Functions do not: they last for the line, and a prompt line that only defines functions says `sh: functions last for one line; put them in a script`. A script run by name is a subshell (nothing it sets, defines or `cd`s to survives); `source` is not.
- **Command words with a `/` run an app by path** in both builds: `./foo`, `../y/foo`, `/sd/apps/foo[.dap]`, resolved against the cwd with `.dap` appended, streamed in a pipeline like a bin (`shell_plain_word` accepts `/`).
- **Jobs.** The runner keeps its trailing `&` on one simple command (no pipe or redirect) as the detached launch of `run -b`; a pipeline or any other `&` goes to `sh`, which makes it a job. `sh` reports `[N] pid` and `Done`/`Exit` lines only at the prompt (`-p`), waits for and reports every live job before it exits, and `wait` has no Ctrl-C of its own (the runner's Ctrl-C stops `sh`, whose jobs the kernel stops with it). `SHELL_JOBS_MAX` 3, `SHELL_JOB_TEXT_MAX` 40.
- **`sh` is an app**: `permissions: 96`, `heap_size` 0 (it borrows the 8 KiB pool like any foreground child), `launchable: false`, in `apps_flash` of every profile whose `init_flash` starts a shell except the two recovery profiles. It can be run directly: `sh FILE [ARGS]`, `sh -c TEXT`.

## Measured (Xtensa, `m5stack-cardputer`, `rambudget.read_app`)

| App | origin/main exec | branch exec | origin/main data | branch data |
| --- | --- | --- | --- | --- |
| `usb_shell` | 19508 | 15536 | 10380 | 10140 |
| `uart_shell` | 19508 | 15536 | 10376 | 10140 |
| `telnet_shell` | 20364 | 16360 | 10660 | 10424 |
| `g_shell` | 23652 | 19644 | 11280 | 11044 |
| `sh` (new) | - | 20948 | - | 5096 |

A resident shell loses about 4 KB of code and 240 B of data; `sh` is resident only while a scripting line runs (the S4 scenario of `dbt system size` checks the boot set with `sh` and the largest flash bin loaded at once).

**S4 (`dbt system size`).** With `sh` loaded beside the boot set and the largest flash bin, the CardPuter exec pool (61440 B) is short on `cardputer-full` by 1064 B, `cardputer-net` by 1776 B and `cardputer-release` by 1476 B; `cardputer-default` passes with 14048 B free. The owner asked for 8192 B to stay free for the command, which would need `sh` at or under about 14.8 KB; the last cut that a non-interactive interpreter does not need (`help`, 268 B of code and 1380 B of data) left `sh` at 20948 B. What remains is the interpreter itself, by function size: `run_pipeline` 1483, `dispatch` 923, `shell_input_range` 703 (the completeness check that refuses an unclosed script, a SCRIPT-01 behaviour and the `sh` syntax-error line), `ctrl_exec` 685, `app_main` 676 (with `sh_main`), `expand_words` 581, `run_andor` 545, `expand_dollar` 482, `cmd_test` 477, `shell_stmt_next_to` 463, `shell_paren_end` 448, `run_script` 444, `ctrl_funcdef` 436. No `known_shortfalls` entry was added.

**Heap.** The three board scripts hold 12785, 9208 and 13306 B live at their peak (a 3072 B script buffer, a 1280 B pipeline workspace per running level, 1536 B for `for` words), above the 8 KiB captured pool `sh` borrows with `heap_size` 0: on a board an over-pool request fails with ENOMEM. The host guard `test_peak_heap` pins the measured peak; the 6144 B target of the spec is not met.

## Stack (LEG-37)

`-fstack-usage` frames of the Xtensa builds. The call graph of the runner has one cycle, `duneos_globmatch` (a glob matcher, not an interpreter level), so `dbt build` cannot size `usb_shell` and its `stack_size` stays an override.

**Runner (`usb_shell`), deepest path.** Entry `app_main` 48 + `shell_run` 592 + `exec_line` 80, then:

| Path | Frames (B) | Through the launch |
| --- | --- | --- |
| a typed command: `run_bg_stmt` 640, `run_app` 976, `run_app_path` 352, `pass_exec_args` 352, `sh_outln` 32, `sh_write` 160, `raw_write` 32 | 2544 | **3264** |
| a streaming pipeline: `run_pipeline` 544, `launch_upstream` 464, `run_app_path` 352, `pass_exec_args` 352, `sh_outln`/`sh_write`/`raw_write` 224 (the glob branch of the launch: 464 + 144 + 80 + 816 + 288 + 32) | 1936 | 2656 |
| the spool through a builtin stage: `run_pipeline` 544, `dispatch` 48, `cmd_cd` 672, `resolve_path` 288, `sh_strlcpy` 32 | 1584 | 2304 |
| the `sh` launch: `handoff` 656, `run_app_path` 352, `pass_exec_args` 352, write chain 224 | 1584 | 2304 |
| the state import: `handoff` 656, `state_read` 400, `shell_open_above_stdio` 48 | 1104 | 1824 |
| tab completion: `shell_run` 592, `complete_line` 672, `comp_scan_bin` 112, `comp_add` 32, `sh_strlcpy` 32 | | 1488 |

The wait/write chain below the launch is ADR 059's estimate of 1200 B. The deepest path is therefore 3264 + 1200 = **4464 B**; with the 2048 B margin and rounded up to 512 the `usb_shell` stack is **6656 B** (it was 11264). The other shells' `stack_size` do not change.

**`sh`, deepest admissible path** (two function or subshell levels, then a script by name, every text `SHELL_BLOCK_DEPTH_MAX` 3 blocks deep, ending in a foreground wait with the job drain): `run_script` 80, `ctrl_exec` 80, `run_stmt_str` 288, `run_andor` 64, `run_pipeline` 576, `dispatch` 48 make a text 1136 B, plus 192 B per open block.

| Part | Frames (B) | Sum |
| --- | --- | --- |
| entry: `app_main` 864, `script_exec` 64, `script_run` 48 | | 976 |
| top text | | 1136 |
| level 1: `call_func` 32 + a text | | 1168 |
| level 2: `call_func` 32 + a text | | 1168 |
| script level: `run_app` 976, `script_exec` 64, `script_run` 48 | | 1088 |
| its text, 3 blocks deep: 1136 + 3 x 192 | | 1712 |
| the last command: `run_app` 976, `run_app_path` 352, `pass_exec_args` 352, write chain 224 | | 1904 |
| the wait and write chain, ADR 059's estimate 1200 + the drain `jobs_pump` 64 + `job_sink` 32 | | 1296 |
| **total** | | **10448** |

`wait` (`cmd_wait` 96, `wait_job` 32, `jobs_pump` 64, `job_sink` 32, then the chain) is shallower. `sh` keeps `stack_size` 11264 (an override: the interpreter is recursive); 10448 is under the 10752 B ceiling (`stack_size` - 512) with 304 B to spare. The 1200 B is an estimate, not a measurement: the board high-water mark (AC31) decides it, and `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` stays armed.

## Consequences

- A line without scripting costs what it did; a scripting line pays one more child (~20 KB of code loaded from flash, bounded at 1000 ms on the board).
- Every shell, including `g_shell` and `telnet_shell`, runs the same `sh`: the interpreter is no longer duplicated per shell, and a fix lands once.
- The runner and `sh` are two builds of one source; `tests/host/` drives both side by side (`test_shell_handoff`) and `sh` alone (`test_shell_script`).
- `/tmp` pressure: a line is limited by what `/tmp` can hold (3071 B of text and the variables); on a board short of it an interpreter line can fail with 126 where the in-process interpreter ran it.
- Alternatives. *Keep the interpreter in `shell_core` and shrink it:* the first revision's offsets (one pipeline function, a heap job table, a slimmer group parser) still missed the exec ceiling by 1692 B. *Drop `( list )` and `&` from the shell:* removes the feature SCRIPT-04 exists for. *A separate interpreter with its own dispatcher:* [037](037-shell-scripting.md) rejected it for duplicating the dispatcher; here `sh` includes the shells' own `shell_cmds.c`, so nothing is duplicated.

## Cross-references

[037](037-shell-scripting.md) (the interpreter and its rejected alternative, reversed here), [059](059-shell-spawn-and-wait.md) (children, wait, Ctrl-C), [016](016-captured-app-exit.md), `specs/SPEC-script-04.md`.
