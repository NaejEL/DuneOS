# ADR 037 — Shell scripting in shell_core (variables, expansion, sequencing)

**Status:** Accepted · 2026-06-13 — control flow added 2026-06-14

## Update (2026-06-14) — control flow + `source` landed

Control flow shipped: `if C; then …; [elif C; then …;] [else …;] fi`,
`for V in WORDS; do …; done` (WORDS expanded — vars + globs), and
`while C; do …; done` (with a runaway guard). A `source FILE` / `.` builtin runs
a script through the same engine. Implementation:
`run_script` splits input into `;`/newline statements (quote-aware, comments
skipped, inline `then`/`do`/`else` bodies split off), then a small recursive
interpreter (`ctrl_exec` over a statement array, `find_block_end` for matching
`fi`/`done` with nesting) executes them; `run_andor` handles `&&`/`||` within a
statement, below which sit the pipeline/assignment layers. Redirect filenames
are now variable-expanded too. Self-test: `boards/<board>/etc/selftest.sh`.

### Update (2026-06-14b) — substitution, arithmetic, break/continue

Added: command substitution `$(cmd)` (runs the command capturing stdout via a
`/tmp` scratch — re-enters the command machinery, protected by the loader's
captured-run **stack guard** so "too deep" is a graceful refusal, not a crash —
*2026-12-10: that guard measured nothing until SUP-02, see ADR 016's SUP-02
paragraph*),
integer arithmetic `$((expr))` (`+ - * / %`, parens, vars — enables counting
loops `i=$((i+1))`), and `break`/`continue` in `for`/`while`.

Still out at this point (since delivered, see the SCRIPT-01 addendum): `case`, interactive
multi-line block entry and line continuation `\<newline>`.

## Context

`exec_line` ran exactly one space-split command per line: no variables, no
quoting, no `$?`, no `;`/`&&`/`||`. The CLI roadmap
([cli-audit-2026-06](../cli-audit-2026-06.md)) calls for a "modern shell" feel,
and light glue scripting is the natural complement to the new text tools
(`grep`/`sed`/`find`). A *full* language (data structures, richer control) is the
job of the PSRAM-gated interpreter ([[ADR-035]]), not the always-present shell —
so this is scoped to lightweight scripting that fits every board.

The shell is a spawned daemon with its own data pool, so static state (a small
variable table) is fine here — unlike captured bins.

## Decision

Add a scripting front-end to the shared dispatcher
([shell_cmds.c](../../apps/system/shell_core/shell_cmds.c)), reaching all three
shells (usb / uart / g_shell). **Implemented now:**

- **Variables.** `NAME=value` assignment (a standalone statement); a fixed table
  (`SH_MAXVARS`). `set` lists them.
- **Expansion.** `$NAME`, `${NAME}`, and `$?` (last exit status), in bare words
  and inside `"..."`. `'...'` is literal.
- **Quoting.** `'...'` (no expansion), `"..."` (expansion, no word-split), and
  `\` escapes.
- **Sequencing.** `;` (always), `&&` (on success), `||` (on failure), split at
  the top level respecting quotes, with short-circuit driven by `$?`.
- **`test` / `[ ]` builtin.** String (`-z -n = !=`), integer
  (`-eq -ne -lt -le -gt -ge`), and file (`-e -f -d`) tests — so conditions have a
  real exit status to branch on.
- **Exit status.** Builtins return status; a captured bin's status comes from
  `duneos_loader_get_captured_exit_code()`; "command not found" → 127.

**Deliberately deferred — control flow (`if`/`while`/`for`):** Proposed, next
step. It needs two things this foundation doesn't: a **statement reader** that
keeps consuming input until a block closes (`fi`/`done`) — interactive
continuation prompts on serial, multi-line accumulation in g_shell — and a small
**block interpreter** over the token stream (with `;`/newline statement
separation *inside* blocks, parsed *before* the `;` splitter runs). Shipping it
untested alongside the rest risked the shared shell; the foundation is the safe,
useful half and the prerequisite for it.

### Non-goals

- **`fg`/`bg`/`kill %N` job control, and concurrent subshells.** Need a process
  model DuneOS does not have (no `fork`). `&`, `jobs`, `wait` and a sequential
  `( list )` subshell came with SCRIPT-04 (addendum below).
- **Post-expansion word splitting.** `$VAR` containing spaces stays one argument
  (safer; a deviation from POSIX noted in `help`).
- **Command substitution `$(...)`.** Feasible on the streaming sink ([[ADR-032]])
  — capture a command's output into a value — but folded into the control-flow
  phase, since both want the same statement-evaluation plumbing.

## Consequences

- The shell feels scriptable: `OUT=/sd/log; grep ERROR $OUT && echo found`.
- All three shells inherit it from one place; no per-backend parser.
- Foundation is bounded and low-risk (one tokenizer + a value table); control
  flow is isolated as a follow-up with a clear design.
- A scripting deviation (no `$VAR` splitting, assignment runs to end of
  statement) is documented in `help` to avoid surprise.

## Alternatives considered

- **Jump straight to full control flow.** Rejected for this pass: the multi-line
  reader + block parser is a sub-project; shipping it untested endangers the
  shared shell. Land the foundation, then build on it.
- **Push all scripting to MicroPython ([[ADR-035]]).** That's PSRAM-only; the
  always-present shell needs light glue on every board.
- **A separate `sh` scripting bin.** Duplicates the dispatcher; the shells
  already share `shell_cmds.c` — the natural home.

## Cross-references

- [[ADR-032]] — streaming output (enables future `$(...)`).
- [[ADR-034]] — pipelines (the other half of "modern shell"; shares the
  statement-evaluation plumbing with control flow).
- [[ADR-035]] — MicroPython (the heavyweight scripting path).
- [cli-audit-2026-06](../cli-audit-2026-06.md) — roadmap context.

## Addendum — SHELL-SPAWN-01: nesting bounds (2026-12-15)

The interpreter's frames are the only ones left on the shell's stack ([059](059-shell-spawn-and-wait.md)), so its recursion is bounded: `source` does not nest (a refusal and `$?` 1), `$(...)` nests twice, and a pipeline's buffers are per-level workspaces in the data pool. A `source` reads into one static 3 KiB buffer.

## Addendum — SCRIPT-01: the rest of the `sh` subset (2026-12-18)

The shell now has positional parameters (`$1`…`$9`, `$#`, `$@`, `"$@"`, `shift`), functions (`name() { …; }`, `local`, `return`), `case … esac`, `\<newline>` continuation, an interactive continuation prompt `> ` (the four `shell_core` shells and `g_shell`, through one shared `shell_feed()`), and scripts run by name (`NAME.sh`, `run NAME.sh`, found on `/bin` → `/sd/bin` → `/sd/apps`, or by a path with a slash). `source FILE [ARGS]` passes arguments the same way. The completeness check (`shell_complete.h`) is pure and is the one place that decides whether a typed or loaded text is a whole command; the host suites are `test_shell_complete` and `test_shell_script` (the shipped `shell_cmds.c` built against a sandbox directory and stub children).

Deviations from a desktop `sh`:

- A script run by name leaves the functions it defined behind it, but the variables it set stay (the cheapest of the options weighed; no per-script variable table).
- There is no word splitting except `"$@"` and `for` lists; `$VAR` is one word.
- A quoted `case` pattern still globs.
- A script cannot run in the background.
- A function named like a built-in is refused; any other name shadows a bin of the same name.

Bounds, all named macros:

| Macro | Value | Where |
| --- | --- | --- |
| `SHELL_NEST_DEPTH_MAX` | 3 | `shell_wait.h`: levels open below the typed line, of every kind (functions, scripts, `$(...)`) |
| `SHELL_NEST_SOURCE_MAX` | 1 | scripts by name count with `source` |
| `SHELL_NEST_CAPTURE_MAX` | 2 | `$(...)` |
| `SHELL_PIPE_LEVELS` | 1 + `SHELL_NEST_DEPTH_MAX` | per-level pipeline workspaces |
| `SHELL_BLOCK_DEPTH_MAX` | 3 | `shell_complete.h`: control blocks nested inside one text |
| `SHELL_FUNC_MAX` | 16 | `shell_script.h`: functions alive at once |
| `SHELL_FUNC_BYTES_MAX` | 3072 | stored function bodies, summed |
| `SHELL_POSITIONAL_MAX` | 9 | `$1`…`$9` |
| `SHELL_PROMPT2` | `"> "` | `shell_complete.h` |

Past a bound the shell prints `shell: nested too deep` (or the table-full / block-too-long line) and sets `$?` to 1 or 2; it never crashes.

**Stack (LEG-37).** The interpreter is recursive, so the new levels share one budget and the engine is built to keep each level's frame small. A level's big buffers live on the heap: function and parameter frames, the statements of a script or body (an array of pointers, built per run), the `for` word list, the `$(...)` command and capture buffers (`subst_append`), an assignment's value (`run_assign`) and the redirection names of a pipeline (`pipe_ws_t`). `dispatch` is out of line so the builtins' locals do not sit under a recursion. A script is read through a 192 B stack chunk into a heap buffer. The `-fstack-usage` frames of the Xtensa `usb_shell` build (`cardputer-full`) on the deepest admissible path, with the three levels at their maximum (function, function, then a script by name: `SHELL_NEST_SOURCE_MAX` is 1) and every text nesting `SHELL_BLOCK_DEPTH_MAX` blocks:

| Part | Frames (B) | Sum |
| --- | --- | --- |
| entry: `shell_run` 592 + `exec_line` 32 | | 624 |
| typed line: `run_script` 80, `ctrl_exec` 80, 3 × (`ctrl_case` 48 + `ctrl_run_range` 32 + `ctrl_exec` 80), `run_stmt_str` 288, `run_andor` 32, `run_pipeline` 560, `dispatch` 48 | | 1568 |
| function level 1: `call_func` 32 + the same 1568 | | 1600 |
| function level 2: `call_func` 32 + the same 1568 | | 1600 |
| script level: `run_app` 1008, `script_exec` 64, `script_run` 32 | | 1104 |
| last text: the 640 + 288 + 32 of the blocks and `run_stmt_str`/`run_andor`, then `run_bg_stmt` 640, `run_app` 1008, `run_app_path` 352 | | 2960 |
| **through `run_app_path`** | | **9456** |
| the wait and write chain below it, ADR 059's estimate | | 1200 |
| **total** | | **10656** |

That leaves 608 B under `usb_shell`'s 11264 B, so no manifest `stack_size` changes (`test_shell_script01.py` holds the ceilings: `usb_shell` ≤ 12288, `telnet_shell` ≤ 12288, no shell grows by more than 1024 B). The sum comes from a longest-path search over the call graph (`-fcallgraph-info=su`) where the only back edges followed are the level edges (bounded by the three counters above) and the block edge (bounded per level by `SHELL_BLOCK_DEPTH_MAX`); a pipeline's streaming branch reaches its expansion only with plain words, so it never re-enters. The ADR 059 note that the interpreter's frames are the only ones on the stack still holds. The board check (high-water mark after the deepest path, `ps` `stack_used` under `stack_size` − 512) is in the SCRIPT-01 board-run row of `ROADMAP.md`.

**RAM.** `shell_cmds.c` is resident app text on the CardPuter (no PSRAM): the usb_shell exec grew by 4.8 KB (14668 to 19436 B) and its data by 656 B (`.data` + `.bss` by 20 B), against ceilings of 5120, 768 and 64. The earlier roadmap line "no new resident RAM" was wrong for exactly that reason.


## Addendum - SCRIPT-04 (background jobs and subshells, 2026-12-18)

**Features.** `cmd [| cmd]... &` (an external command or a pipeline of up to four) starts the shell's own spawned children as a **job**: `[N] pid` is printed, `$!` is the last pid, `jobs` lists the table, `wait [%N|PID]` waits (127 for an unknown job, 130 on Ctrl-C), and a finished job is reported as `[N] Done|Exit S text` before the next prompt. The same code runs a foreground pipeline (`run_pipeline(stmt, bg)`), and the same wait loops drain a job's relay while a foreground command waits (`jobs_pump`). A line editor that is idle drains jobs on its read timeout (`shell_jobs_idle()`, called only from `read_line`'s timeout branch), wiping and repainting the prompt line. `( list )` runs the list in a subshell: a frame with a variable journal, the functions it defines retired when it ends and the working directory restored, so nothing leaks out, `exit` leaves only the subshell and `$?` is the list's status. The splitter keeps a `( ... )` group in one statement (quote, comment and `case` pattern aware) and `shell_input_check` asks for more input until it closes. A statement-level `&` ends the statement and stays on it, so `a & b` is two statements; `a&b` stays one.

**Deviations.** `&` is refused (status 1) on in-shell constructs: a builtin, a function, a script, `( ... )`, a pipeline with a builtin stage. A subshell is not concurrent and is only the first stage of a pipeline. No `fg`, `bg` or `kill %N`. A job is a child of the shell and stops with it; `run -b` stays the detached launch.

**Bounds.**

| Macro | Value | Where |
| --- | --- | --- |
| `SHELL_JOBS_MAX` | 3 | `shell_jobs.h`: jobs alive at once |
| `SHELL_JOB_TEXT_MAX` | 40 | `shell_jobs.h`: command text kept per job |
| `SHELL_STREAM_MAX` | 4 | stages per pipeline; `SHELL_JOBS_MAX + SHELL_STREAM_MAX - 1` = 6 = `DUNEOS_CHILD_PER_PARENT` |
| `SHELL_NEST_DEPTH_MAX` | 3 | a subshell takes one of the levels |

The job table (`shell_jobs_t`) is heap-allocated while a job exists and freed when the last one is dropped, so the resident data cost is the code alone.

**Stack (LEG-37).** `-fstack-usage` frames of the Xtensa `usb_shell` build, same path and method as above (a subshell level costs `run_subshell` 32 where a function level costs `call_func` 32; `run_bg_stmt` is gone, `run_pipeline` is 576 and `run_andor` 48):

| Part | Frames (B) | Sum |
| --- | --- | --- |
| entry: `shell_run` 592 + `exec_line` 32 | | 624 |
| typed line: `run_script` 80, `ctrl_exec` 80, 3 x (48 + 32 + 80), `run_stmt_str` 288, `run_andor` 48, `run_pipeline` 576, `dispatch` 48 | | 1600 |
| level 1 (function or subshell): 32 + the same 1600 | | 1632 |
| level 2: 32 + the same 1600 | | 1632 |
| script level: `run_app` 1008, `script_exec` 64, `script_run` 32 | | 1104 |
| last text: 640 + 288 + 48, then `run_pipeline` 576, `dispatch` 48, `run_app` 1008, `run_app_path` 352 | | 2960 |
| **through `run_app_path`** | | **9552** |
| the wait and write chain below it, ADR 059's estimate | | 1200 |
| **total** | | **10752** |

That is the 10752 B ceiling (`stack_size` 11264 - 512) to the byte, with no margin. The drain inside a foreground wait adds `jobs_pump` 64 + `job_sink` 32 (96 B) to the chain's estimate, so that path is 10848 B by this method, 96 B over the ceiling; the estimate of 1200 B is ADR 059's, not a measurement, and the board high-water mark (SCRIPT-04 board run, AC20) decides it. `wait` itself (`cmd_wait` 96, `wait_job` 32, `jobs_pump` 64, `job_sink` 32, then the write chain) hangs off `dispatch` and is shallower than `run_app`. The prompt-time drain: `shell_run` 592, `read_line`, `shell_jobs_idle`, `jobs_show` 176, `jobs_pump` 64, `job_sink` 32, `stream_sink` 32, `sh_write` 160, `raw_write` 32 is far under the ceiling. No manifest `stack_size` changes.

**RAM.** `usb_shell` exec for `m5stack-cardputer` grew from 19508 B to 23248 B (+3740 B) and data from 10380 B to 10620 B (+240 B), against SPEC-script-04's +2048 B and +256 B. The exec ceiling is **missed by 1692 B**. Offsets tried: one `run_pipeline` for the foreground and the job path (the old `run_bg_stmt`, `pipeline_streamable` and `run_job` are gone), `jobs_show`/`cmd_wait` consolidated, the job table heap-allocated, statement slots sized to the script, `shell_paren_end` slimmed. The new group parser (`shell_paren_end`, the wider `shell_input_range`/`shell_stmt_next_to`) is 1.3 KB of it and the job code about 1.4 KB; a smaller shell would drop `( list )` or the in-line drain.

