# ADR 074 — The script interpreter is a bin: `/bin/sh`, and the resident shells are line runners

**Status:** Proposed · 2026-12-18 (revision 4: SCRIPT-04 is a PSRAM-board capability; a board without PSRAM keeps SCRIPT-01 resident, unchanged) — accepted once the headless board run of `specs/SPEC-script-04.md` (AC31) passes on the T-Embed CC1101.

## Context

[037](037-shell-scripting.md) put the interpreter in `shell_core/shell_cmds.c`, which every resident shell (`usb_shell`, `uart_shell`, `telnet_shell`, `jtag_shell`, `g_shell`) `#include`s. SCRIPT-04's first revision added `&`, `jobs`, `wait` and subshells to that file: `usb_shell` grew from 19508 B to 23248 B of code, and the CardPuter's boot set pays that in the exec pool for every resident shell, whether or not anything scripts. RAM is the project's scarcest resource; a typed line is almost never a script.

The second revision moved the whole interpreter into `/bin/sh` and made every resident shell a thin line runner. On the CardPuter that broke two things the owner then ruled on (2026-12-18, "per board"): a script that ran in the shell on `main` had to start a 21 KB child beside the launcher, and the exec pool had no room for `sh` and a command beside the boot set on three profiles. The third revision kept the interpreter in the CardPuter shell and added a hand-off to `sh`; it ended 1996 B of code above `main` and failed S4 on three profiles. The fourth, below, drops the hand-off: RAM is the priority, so a board without PSRAM pays nothing for a feature it cannot afford.

## Decision

- **One source, three builds** (`shell_config.h` chooses; no chip is named). `SHELL_SH` is `apps/system/bin/sh`: the whole interpreter and the SCRIPT-04 additions (`( list )`, `&` jobs, `jobs`, `wait`, `$!`). `SHELL_OLD` (`SHELL_FULL` without `SHELL_SH`) is the SCRIPT-01 shell exactly as on `main`: every SCRIPT-04 difference in the shared sources sits behind `#ifndef SHELL_OLD`. `SHELL_THIN` is a line runner: simple commands, pipelines of up to four stages, redirects, variables, globs, `;` `&&` `||`, the builtins, `jobs`, `wait`, `$!` and `cmd &` on a simple external command, which is a job of the shell that read it. There is one copy of each interpreter function; the builds differ by compile-time selection (`test_shell_sh.py`).
- **The board's PSRAM decides the resident shell.** `DUNEOS_HAS_PSRAM` (boardgen, from `psram_size_mb`) is in the app-side `<duneos/board.h>`. A board **without PSRAM** (CardPuter, KinCony A16) builds the resident shells `SHELL_OLD`: the `.dap` of `usb_shell`, `uart_shell`, `telnet_shell` and `g_shell` is byte-identical to `main`'s, there is no hand-off code (no `shell_needs_sh`, no state files, no `sh` launch), SCRIPT-04 constructs keep `main`'s behaviour and messages (`'&' must end a simple command`, the `(` syntax error), `sh` is in no profile of the board, and `usb_shell` keeps its 11264 B stack. A board **with PSRAM** (T-Embed, Guition) builds `SHELL_THIN`, which hands every interpreter line to `sh`; `usb_shell` takes the smaller `stack_size_psram` 6656 (a dbt-only manifest field like `heap_size_psram`).
- **What goes to `sh`** (thin runner only). `shell_needs_sh()` (`shell_handoff.h`, a pure scan: quotes and comments aware): a `$(`, an unquoted `(` or `)`, a keyword or interpreter builtin at command position (`if`, `for`, `while`, `case`, `{`, `source`, `.`, `local`, `shift`, `return`, `break`, `continue`), a word ending in `.sh` and a `&` that is not the trailing `&` of one simple command. `jobs` and `wait` are builtins of the resident shell, which keeps the jobs it starts (SHELL-RUN-01).
- **The state travels through `/tmp`.** The runner writes `/tmp/.sh_in.<pid>` (the working directory, the variables, `$?`, the text, byte for byte, up to 3071 B) and `sh` writes `/tmp/.sh_out.<pid>` (the cwd, the variables, its exit code) before it exits. The runner reads it back with a streaming parser (a 128 B stack chunk; `read()` must not target a heap buffer, SCRIPT-01 lesson), removes both files, and its `$?` is `sh`'s exit code. A refused spawn, a missing `sh` (127) or a state that cannot be written (126) prints one line and leaves the prompt's state alone.
- **What a line leaves behind** (thin runner). Variables a line sets and the directory it changes to persist (they come back). Functions do not cross to `sh`: a line that only defines functions in `sh` says `sh: functions last for one line; put them in a script`. In `sh` a script run by name is a subshell (nothing it sets, defines or `cd`s to survives) and `source` is not.
- **Command words with a `/` run an app by path** in the `sh` and thin builds: `./foo`, `../y/foo`, `/sd/apps/foo[.dap]`, resolved against the cwd with `.dap` appended, streamed in a pipeline like a bin (`shell_plain_word` accepts `/`). A `SHELL_OLD` shell has none.
- **Jobs.** A trailing `&` on one simple command is a job of the resident shell (SHELL-RUN-01; `run` and `run -b` are gone, `start-stop-daemon -S -b -x PATH` is the detached launch that outlives the shell); a pipeline, a list or any other `&` goes to `sh`, which makes it a job it starts itself. `sh` reports `[N] pid` and `Done`/`Exit` lines only at the prompt (`-p`), waits for and reports every live job before it exits, and `wait` has no Ctrl-C of its own (the runner's Ctrl-C stops `sh`, whose jobs the kernel stops with it). `SHELL_JOBS_MAX` 3, `SHELL_JOB_TEXT_MAX` 38.
- **`sh` is an app**: `permissions: 24575` (every bit but FIRMWARE, see the addendum of [ADR 047](047-fs-read-and-device-bits-at-call-time.md); first 96), `heap_size` 0 (it borrows the 32 KiB captured pool of a PSRAM board like any foreground child), `launchable: false`, in `apps_flash` of the profiles of boards with PSRAM whose `init_flash` starts a shell, except the recovery profiles (`test_sh_ships_only_where_the_board_has_psram`). It can be run directly: `sh FILE [ARGS]`, `sh -c TEXT`.

## Measured (Xtensa, `rambudget.read_app`)

| App | `main` exec | CardPuter exec | T-Embed (thin) exec | `main` data | CardPuter data | T-Embed data |
| --- | --- | --- | --- | --- | --- | --- |
| `usb_shell` | 19508 | 19508 | 15032 | 10380 | 10380 | 10144 |
| `uart_shell` | 19508 | 19508 | 15032 | 10376 | 10376 | 10140 |
| `telnet_shell` | 20364 | 20364 | 15864 | 10660 | 10660 | 10424 |
| `g_shell` | 23652 | 23652 | 18064 | 11280 | 11280 | 10976 |
| `sh` (new) | - | not shipped | 21000 | - | not shipped | 5096 |

**The CardPuter shells are `main`'s files**: the four `.dap` are byte-identical to a build of `origin/main`, so every `cardputer-*` `system size` row is as on `main` (S2a headroom 4968 B on `cardputer-release`). The `launcher` and `iconcache` of the same tree are unchanged.

**S4 (`dbt system size`).** It applies where `sh` is in the profile: the four T-Embed profiles, which pass every scenario. The CardPuter and KinCony profiles have no S4 row. No `known_shortfalls` entry was added.

**Heap.** `sh` allocates from the pool it borrows, so its peak live heap must stay under it: `test_peak_heap` holds `PEAK_POOL_PSRAM` 24576 B (3/4 of the 32 KiB pool). Typed lines peak at 1.3 to 2.2 KB, `script04.sh` at 10.0 KB, `script04.sh deep` at 11.5 KB. The script buffer is sized to the file (`stat`) and the statement vector to the text (`strlen / 2 + 3` entries).

## Stack (LEG-37)

`-fstack-usage` frames of the Xtensa builds. The call graph of the runner has one cycle, `duneos_globmatch` (a glob matcher, not an interpreter level), so `dbt build` cannot size `usb_shell` and its `stack_size` stays an override.

**Thin runner (`usb_shell`, a board with PSRAM), deepest path.** Entry `app_main` 48 + `shell_run` 592 + `exec_line` 80, then:

| Path | Frames (B) | Through the launch |
| --- | --- | --- |
| a typed command: `run_bg_stmt` 640, `run_app` 976, `run_app_path` 352, `pass_exec_args` 352, `sh_outln` 32, `sh_write` 160, `raw_write` 32 | 2544 | **3264** |
| a streaming pipeline: `run_pipeline` 544, `launch_upstream` 464, `run_app_path` 352, `pass_exec_args` 352, `sh_outln`/`sh_write`/`raw_write` 224 (the glob branch of the launch: 464 + 144 + 80 + 816 + 288 + 32) | 1936 | 2656 |
| the spool through a builtin stage: `run_pipeline` 544, `dispatch` 48, `cmd_cd` 672, `resolve_path` 288, `sh_strlcpy` 32 | 1584 | 2304 |
| the `sh` launch: `handoff` 656, `run_app_path` 352, `pass_exec_args` 352, write chain 224 | 1584 | 2304 |
| the state import: `handoff` 656, `state_read` 400, `shell_open_above_stdio` 48 | 1104 | 1824 |
| tab completion: `shell_run` 592, `complete_line` 672, `comp_scan_bin` 112, `comp_add` 32, `sh_strlcpy` 32 | | 1488 |

The wait/write chain below the launch is ADR 059's estimate of 1200 B. The deepest path is therefore 3264 + 1200 = **4464 B**; with the 2048 B margin and rounded up to 512 the `usb_shell` stack is **6656 B** (it was 11264). The other shells' `stack_size` do not change. On a board without PSRAM the shell is `main`'s and keeps its 11264 B (ADR 037's 10656 B sum).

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
- Every shell, including `g_shell` and `telnet_shell`, runs the same `sh`; a board with PSRAM no longer carries the interpreter in each resident shell; a board without PSRAM keeps it there and has no `sh`, so `( list )` and a `&` after anything but one simple command are not available on it (SHELL-RUN-01: its own shell keeps the jobs of a simple `cmd &`).
- The runner and `sh` are builds of one source; `tests/host/` drives the thin runner and `sh` side by side (`test_shell_handoff`), the unchanged SCRIPT-01 build (`test_shell_script_full`, `test_shell_handoff_full`) and `sh` alone (`test_shell_script`).
- `/tmp` pressure (PSRAM boards): a line handed to `sh` is limited by what `/tmp` can hold (3071 B of text and the variables); on a board short of it an interpreter line can fail with 126.
- Alternatives. *Keep the interpreter in `shell_core` and shrink it:* the first revision's offsets (one pipeline function, a heap job table, a slimmer group parser) still missed the exec ceiling by 1692 B. *Drop `( list )` and `&` from the shell:* removes the feature SCRIPT-04 exists for. *A separate interpreter with its own dispatcher:* [037](037-shell-scripting.md) rejected it for duplicating the dispatcher; here `sh` includes the shells' own `shell_cmds.c`, so nothing is duplicated.

## Cross-references

[037](037-shell-scripting.md) (the interpreter and its rejected alternative, reversed here), [059](059-shell-spawn-and-wait.md) (children, wait, Ctrl-C), [016](016-captured-app-exit.md), `specs/SPEC-script-04.md`.

## Addendum - jobs and the deepest path (SHELL-RUN-01)

A job adds one child slot and one `shell_jobs_t` entry to the shell's side, not to `sh`'s: a line ending in `&` that the resident shell reads is a job of that shell, and one that `sh` runs is a job `sh` starts itself and waits for. Each job costs about 1.3 KB of kernel heap while it lives (`child_ext_t` 1136 B and two semaphores of 84 B), 3 jobs at most. The `-fstack-usage` frames of the `usb_shell` build (`cardputer-full`), before and after: the launch path of a foreground command, `shell_run` 592 + `exec_line` 32 + `run_andor` 48 + `run_pipeline` 592 (496 after) + `run_app_path` 384 (`try_run_bin` 336 after, with the path buffer) + `child_start` (new, 48) + `pass_exec_args` 352, is 2000 B before and 1904 B after, so the 608 B that ADR 037's deepest path left under the 11264 B stack become 704 B when that path ends in a launch; the path of a job, `shell_run` 592 + `exec_line` 32 + `run_andor` 48 + `job_start` 32 + `job_launch` 176 + `child_start` 48 + `pass_exec_args` 352, is 1280 B, and the report at the prompt (`jobs_show` 176 + `jobs_pump` 64) 832 B. The two largest frames of the old launch path, `run_app` 1008 B and `run_bg_stmt` 656 B, are gone (the largest frame of the shell is `glob_expand`, 816 B, was 1008 B), and no `stack_size` changes. These are compiler figures, not a board measurement: the launch path is the deepest one the change touches and the first risk of the board run (LEG-37, three cold boots per board, boot-stack margin of at least 844 B). Code (text and literals) of `usb_shell` from the built images: 23344 B before, 24208 B after (+864 B, limit +900 B; re-read from a fresh `buildall` as the `.text` section, 24205 B); its `.rodata` + `.data` + `.bss` 11116 B before, 11104 B after. `uart_shell` is the same source built with the M5 Core flags (Xtensa LX6): code 23328 B before, 24196 B after (+868 B, limit +900 B), `.rodata` + `.data` + `.bss` -12 B (limit +64 B). `python3 tools/dbt.py system size` for the CardPuter's launcher + iconcache stage (`cardputer-full`, `cardputer-release`) is short by 6344 B after, against 5480 B on the parent: the difference, +864 B, is the shell's own growth. `start-stop-daemon` (the CardPuter build, as the sysbin stores it) is 8020 B, 2 LittleFS blocks of 4096 B (AC12: at most 2); a first version was 10064 B, 3 blocks, and what brought it under is no `getenv` (the libc lock and mutex stubs it pulls in), one writer for the arguments file instead of the shell's callback layer, one failure path and one `.dap`-and-`$PATH` resolution. The margin under the 11264 B stack is a LEG-37 risk: the deepest launch path (1904 B) and the job path (1280 B) are compiler figures, and the margin they leave (704 B) is checked only on a board. The stack and RAM figures of the deepest path are checked on the boards by `tests/board/shell-run-01.yaml`.
