# ADR 074 — The script interpreter is a bin: `/bin/sh`, and the resident shells are line runners

**Status:** Proposed · 2026-12-18 (revision 3: per board, owner decision) — accepted once the headless board runs of `specs/SPEC-script-04.md` (AC31) pass on the CardPuter and the T-Embed CC1101, and the owner has ruled on the CardPuter ceiling and S4.

## Context

[037](037-shell-scripting.md) put the interpreter in `shell_core/shell_cmds.c`, which every resident shell (`usb_shell`, `uart_shell`, `telnet_shell`, `jtag_shell`, `g_shell`) `#include`s. SCRIPT-04's first revision added `&`, `jobs`, `wait` and subshells to that file: `usb_shell` grew from 19508 B to 23248 B of code, and the CardPuter's boot set pays that in the exec pool for every resident shell, whether or not anything scripts. RAM is the project's scarcest resource; a typed line is almost never a script.

The second revision moved the whole interpreter into `/bin/sh` and made every resident shell a thin line runner. On the CardPuter that broke two things the owner then ruled on (2026-12-18, "per board"): a script that ran in the shell on `main` had to start a 21 KB child beside the launcher, and the exec pool had no room for `sh` and a command beside the boot set on three profiles. So the split is decided by the board.

## Decision

- **One source, three builds** (`shell_config.h` chooses; no chip is named). `SHELL_SH` is `apps/system/bin/sh`: the whole interpreter and the SCRIPT-04 additions (`( list )`, `&` jobs, `jobs`, `wait`, `$!`). `SHELL_FULL` is the SCRIPT-01 interpreter exactly as on `main`. `SHELL_THIN` is a line runner: simple commands, pipelines of up to four stages, redirects, variables, globs, `;` `&&` `||`, the builtins, `cmd &` on a simple external command and `run [-b]`. There is one copy of each interpreter function; the builds differ by compile-time selection (`test_shell_sh.py`).
- **The board's PSRAM decides the resident shell.** `DUNEOS_HAS_PSRAM` (boardgen, from `psram_size_mb`) is in the app-side `<duneos/board.h>`. A board **without PSRAM** (the CardPuter) builds the resident shells `SHELL_FULL`: every script and block that ran in the shell on `main` still runs in it, with its variables and functions persisting at the prompt, and `usb_shell` keeps its 11264 B stack (`stack_size_psram`, a dbt-only manifest field like `heap_size_psram`, holds the thin value). A board **with PSRAM** (T-Embed, Guition) builds `SHELL_THIN`, which hands every interpreter line to `sh`, and `usb_shell` has a 6656 B stack there.
- **What goes to `sh`.** `shell_needs_sh()` (`shell_handoff.h`, a pure scan: quotes and comments aware) decides per board. *Thin*: a `$(`, an unquoted `(` or `)`, a keyword or interpreter builtin at command position (`if`, `for`, `while`, `case`, `{`, `source`, `.`, `local`, `shift`, `return`, `break`, `continue`, `jobs`, `wait`), a word ending in `.sh` (also behind `run` or `run -b`) and a `&` that is not the trailing `&` of one simple command. *Full*: only what SCRIPT-04 added: a `(` that opens a group (not `f()`, `$(` or a `case` pattern), a `&` that is not the trailing one of a simple command, `$!`, `jobs` and `wait` leading a statement. A script run by name whose text needs `sh` in that sense (the check reads the file the shell has loaded) is run as `sh NAME ARGS`; any other script stays in the shell. The runner starts `/bin/sh -p IN OUT` as one foreground child (ADR 059), so Ctrl-C stops it with `duneos_child_stop` and `$?` is 130.
- **The state travels through `/tmp`.** The runner writes `/tmp/.sh_in.<pid>` (the working directory, the variables, `$?`, the text, byte for byte, up to 3071 B) and `sh` writes `/tmp/.sh_out.<pid>` (the cwd, the variables, its exit code) before it exits. The runner reads it back with a streaming parser (a 128 B stack chunk; `read()` must not target a heap buffer, SCRIPT-01 lesson), removes both files, and its `$?` is `sh`'s exit code. A refused spawn, a missing `sh` (127) or a state that cannot be written (126) prints one line and leaves the prompt's state alone.
- **What a line leaves behind.** Variables a line sets and the directory it changes to persist (they come back). Functions do not cross to `sh`: a line that only defines functions in `sh` says `sh: functions last for one line; put them in a script`. In `sh` a script run by name is a subshell (nothing it sets, defines or `cd`s to survives) and `source` is not; in a `SHELL_FULL` shell both behave as on `main`, except that a script with a SCRIPT-04 construct is `sh`'s and so a subshell. A `source`d file with such a construct is not handed over: on a board without PSRAM it stops at the first `(`.
- **Command words with a `/` run an app by path** in every build: `./foo`, `../y/foo`, `/sd/apps/foo[.dap]`, resolved against the cwd with `.dap` appended, streamed in a pipeline like a bin (`shell_plain_word` accepts `/`).
- **Jobs.** A trailing `&` on one simple command (no pipe or redirect) stays the detached launch of `run -b`; a pipeline or any other `&` goes to `sh`, which makes it a job. `sh` reports `[N] pid` and `Done`/`Exit` lines only at the prompt (`-p`), waits for and reports every live job before it exits, and `wait` has no Ctrl-C of its own (the runner's Ctrl-C stops `sh`, whose jobs the kernel stops with it). `SHELL_JOBS_MAX` 3, `SHELL_JOB_TEXT_MAX` 40.
- **`sh` is an app**: `permissions: 96`, `heap_size` 0 (it borrows the captured pool like any foreground child: 8 KiB without PSRAM, 32 KiB with), `launchable: false`, in `apps_flash` of every profile whose `init_flash` starts a shell except the two recovery profiles. It can be run directly: `sh FILE [ARGS]`, `sh -c TEXT`.

## Measured (Xtensa, `rambudget.read_app`)

| App | `main` exec | CardPuter (full) exec | T-Embed (thin) exec | `main` data | CardPuter data | T-Embed data |
| --- | --- | --- | --- | --- | --- | --- |
| `usb_shell` | 19508 | **21504** | 15032 | 10380 | **10636** | 10144 |
| `uart_shell` | 19508 | 21504 | 15032 | 10376 | 10632 | 10140 |
| `telnet_shell` | 20364 | 22328 | 15864 | 10660 | 10916 | 10424 |
| `g_shell` | 23652 | 25616 | 18064 | 11280 | 11536 | 10976 |
| `sh` (new) | - | 21000 | 21000 | - | 5096 | 5096 |

**The CardPuter ceiling is missed.** The owner asked for the full runner to end at or below `main`'s 19508 / 10380 on `usb_shell`; it ends 1996 B of code and 256 B of data above. The hand-off is the cost: with `shell_needs_sh` stubbed to 0 the build is 19776 / 10536, so the hand-off code is 1728 B (`shell_needs_sh` 762, `state_write` 297, `state_read` 249, `handoff` 216, `state_put` 69, `shell_hand_kw` 80) and the remaining 268 B is shared code SCRIPT-04 changed (`shell_stmt_next_to`, `shell_amp_scan`, `run_pipeline`). Tried, with what each gained: guarding every SCRIPT-04-only helper of the pure headers (`shell_paren_end`, the group branches of `shell_pipe_split`, `shell_stage_redirs`, `shell_input_range`, `shell_amp_scan`) behind `SHELL_SH`, 492 B; a compact one-pass classifier for the full build in place of the thin one, 92 B; starting `sh` through `run_app` instead of `handoff`'s own resolve, 40 B (reverted: it changes the "sh: command not found" line and status). What is left is the hand-off protocol itself. Nothing in the shell was cut to pay for it, and the ceiling was not raised. `cardputer-full`, `-net` and `-release` also fail S2a (the launcher beside `iconcache`, not gating) by 2120 B, which passed on `main`.

**S4 (`dbt system size`).** `sh` plus the largest flash bin beside the boot set is the case of a line with a SCRIPT-04 construct on a board without PSRAM; on the T-Embed, where the thin runner hands every interpreter line over, it is every scripting line. CardPuter: `cardputer-default` passes; `cardputer-full` is short by 7084 B, `cardputer-net` by 13764 B, `cardputer-release` by 7496 B (exec pool 61440 B). T-Embed: `t-embed-default`, `-full`, `-gfx` and `-release` pass every scenario. No `known_shortfalls` entry was added: the three CardPuter rows are the owner's to rule on.

**Heap.** `sh` allocates from the pool it borrows, so its peak live heap must stay under it: `test_peak_heap` holds two named ceilings, `PEAK_POOL_NO_PSRAM` 6144 B (the 8 KiB captured pool less allocator overhead) and `PEAK_POOL_PSRAM` 24576 B (the 32 KiB pool). A board without PSRAM only runs SCRIPT-04 lines in `sh`; typed lines peak at 1.3 to 2.2 KB. The script buffer is now sized to the file (`stat`) instead of a fixed 3072 B, and the statement vector to the text (`strlen / 2 + 3` entries), so a one-line text takes 1.5 KB less. A board script is a heavier case: `script04.sh` peaks at 10.0 KB (a function call inside a subshell is already 5.8 KB, a 1280 B pipeline workspace per running level), `script01.sh` at 10.4 KB and `selftest.sh` at 8.4 KB, all under the 32 KiB pool of a board with PSRAM and over the 8 KiB one. `script04.sh deep` (the deepest path) peaks at 11.5 KB. The workspace cannot be cut below that without changing what a level may hold; a manifest `heap_size` of 12288 would cost 12 KiB of the app arena while `sh` runs, which the S4 rows above cannot afford, so `sh` keeps `heap_size` 0 and a script on a board without PSRAM that nests deeper than the pool answers `out of memory` (a line, status 1) instead of running. `script04.sh` is therefore a board check for a board with PSRAM; the CardPuter runs the typed lines of the checklist in `specs/SPEC-script-04.md`.

## Stack (LEG-37)

`-fstack-usage` frames of the Xtensa builds. The call graph of the runner has one cycle, `duneos_globmatch` (a glob matcher, not an interpreter level), so `dbt build` cannot size `usb_shell` and its `stack_size` stays an override.

**Runner (`usb_shell`, a board with PSRAM), deepest path.** Entry `app_main` 48 + `shell_run` 592 + `exec_line` 80, then:

| Path | Frames (B) | Through the launch |
| --- | --- | --- |
| a typed command: `run_bg_stmt` 640, `run_app` 976, `run_app_path` 352, `pass_exec_args` 352, `sh_outln` 32, `sh_write` 160, `raw_write` 32 | 2544 | **3264** |
| a streaming pipeline: `run_pipeline` 544, `launch_upstream` 464, `run_app_path` 352, `pass_exec_args` 352, `sh_outln`/`sh_write`/`raw_write` 224 (the glob branch of the launch: 464 + 144 + 80 + 816 + 288 + 32) | 1936 | 2656 |
| the spool through a builtin stage: `run_pipeline` 544, `dispatch` 48, `cmd_cd` 672, `resolve_path` 288, `sh_strlcpy` 32 | 1584 | 2304 |
| the `sh` launch: `handoff` 656, `run_app_path` 352, `pass_exec_args` 352, write chain 224 | 1584 | 2304 |
| the state import: `handoff` 656, `state_read` 400, `shell_open_above_stdio` 48 | 1104 | 1824 |
| tab completion: `shell_run` 592, `complete_line` 672, `comp_scan_bin` 112, `comp_add` 32, `sh_strlcpy` 32 | | 1488 |

The wait/write chain below the launch is ADR 059's estimate of 1200 B. The deepest path is therefore 3264 + 1200 = **4464 B**; with the 2048 B margin and rounded up to 512 the `usb_shell` stack is **6656 B** (it was 11264). The other shells' `stack_size` do not change. On a board without PSRAM the shell is `SHELL_FULL` and keeps `main`'s 11264 B (ADR 037's 10656 B sum): the hand-off adds `handoff` 656 and `run_app` 976 below `script_exec`, 1904 B in all against 3400 B of the interpreter's own leaf there, so the deepest path does not grow.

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
- Every shell, including `g_shell` and `telnet_shell`, runs the same `sh`; a board with PSRAM no longer carries the interpreter in each resident shell, and a board without it carries it in the shell and once more in `sh` (21 KB of flash, loaded only for a SCRIPT-04 line).
- The runner and `sh` are builds of one source; `tests/host/` drives the thin runner and `sh` side by side (`test_shell_handoff`), the full runner (`test_shell_script_full`, `test_shell_handoff_full`) and `sh` alone (`test_shell_script`).
- `/tmp` pressure: a line is limited by what `/tmp` can hold (3071 B of text and the variables); on a board short of it an interpreter line can fail with 126 where the in-process interpreter ran it.
- Alternatives. *Keep the interpreter in `shell_core` and shrink it:* the first revision's offsets (one pipeline function, a heap job table, a slimmer group parser) still missed the exec ceiling by 1692 B. *Drop `( list )` and `&` from the shell:* removes the feature SCRIPT-04 exists for. *A separate interpreter with its own dispatcher:* [037](037-shell-scripting.md) rejected it for duplicating the dispatcher; here `sh` includes the shells' own `shell_cmds.c`, so nothing is duplicated.

## Cross-references

[037](037-shell-scripting.md) (the interpreter and its rejected alternative, reversed here), [059](059-shell-spawn-and-wait.md) (children, wait, Ctrl-C), [016](016-captured-app-exit.md), `specs/SPEC-script-04.md`.
