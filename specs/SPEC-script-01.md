# SPEC — SCRIPT-01: finish the `sh` subset of the DuneOS shell

Status: APPROVED (owner, 2026-12-18) — every open-question default taken
Blocking questions: none
Files scope: apps/system/shell_core/**, apps/user/g_shell/g_shell.c, apps/system/usb_shell/duneos.yaml, apps/system/uart_shell/duneos.yaml, apps/system/telnet_shell/duneos.yaml, apps/system/jtag_shell/duneos.yaml, apps/user/g_shell/duneos.yaml, tests/host/test_shell_*.c, tests/host/Makefile, tools/dbt/tests/test_shell_script01*.py, boards/m5stack-cardputer/etc/*.sh, docs/adr/037-shell-scripting.md, docs/adr/README.md, docs/user/running-apps.md, docs/user/shell-scripting.md, mkdocs.yml, ROADMAP.md, CHANGELOG.md
Depends on: none (builds on SHELL-SPAWN-01 / ADR 059, already merged; its open board runs do not block this)
Delivered when: the host and build gates pass, and the on-board checklist (AC22) passes on the M5Stack CardPuter (`cardputer-full`) and the LilyGo T-Embed CC1101 (`t-embed-release`), with the results recorded in ROADMAP §6. This is a LEG-37 change: it changes what every shell links and how deep the interpreter can recurse.

## Context

Base: `origin/main` at `140cd52e`. The local checkout is behind, so everything below was read with `git show origin/main:`. The rgkb index is fresh. The knowledge base has no note on the shell.

- **The interpreter.** It lives in one translation unit, `apps/system/shell_core/shell_cmds.c` (1570 lines). Five shells include it:
  - `usb_shell`, `uart_shell`, `telnet_shell` and `jtag_shell` include it through `shell_core.c:361`. `shell_core.c` also holds the line editor `read_line` and the loop `shell_run`.
  - `g_shell` includes it directly (`apps/user/g_shell/g_shell.c:90`) and calls `exec_line` from its own loop (`:265`).
- **What the interpreter already does** (ADR 037 and its updates):
  - Variables live in a fixed table: `SH_MAXVARS` 12 × (`SH_VARNAME` 24 + `SH_VARVAL` 192).
  - Expansion: `$NAME`, `${NAME}`, `$?`, `$(...)` and `$((...))`. There is no post-expansion word splitting.
  - Sequencing with `;`, `&&` and `||`.
  - Control flow: `if/elif/else`, `for`, `while`, `break` and `continue`, run by the engine `run_script` → `ctrl_exec` / `find_block_end` / `kw`. `run_script` holds a `stmts[192]` array on the stack.
  - The builtins `test`/`[`, and `source`/`.` (`cmd_source`). `source` reads the script into a malloc'd `SOURCE_MAX` 3072 B buffer and truncates longer scripts.
- **What is missing.** ADR 037's "Still out" paragraph lists `case`, interactive multi-line entry and `\<newline>`. The ROADMAP item SCRIPT-01 (ROADMAP.md line ~1083) lists:
  - positional parameters `$1`…`$9`, `$#`, `$@`, `shift`;
  - functions `name() { …; }` with `local` and `return`;
  - `case … esac`;
  - `\<newline>`;
  - a continuation prompt;
  - a script runnable by name on `/bin` → `/sd/bin` → `/sd/apps`.
- **Today's behaviour that matters:**
  - `expand_dollar` reads a whole name run, so `$1abc` looks up a variable named `1abc`.
  - A bare command word is looked up only in `/bin` and `/sd/bin`, always with `.dap` appended (`bin_path`).
  - `run` uses `shell_run_resolve` (`shell_run_path.h`, `SHELL_RUN_DIRS` = `/bin`, `/sd/bin`, `/sd/apps`), which also appends `.dap`.
  - `exit` always ends the shell (`dispatch`: `duneos_exit(0)`).
  - `read_line` returns 0 both for Ctrl-C and for the 5 s idle reprint.
- **Nesting bounds** (`shell_wait.h`): `SHELL_NEST_SOURCE_MAX` 1, `SHELL_NEST_CAPTURE_MAX` 2, `SHELL_PIPE_LEVELS`.
- **Stack** (ADR 059):
  - `usb_shell` `stack_size` is 11264 B. ADR 059 adds up the deepest path at about 10.4 KiB.
  - The board measured a high-water mark of 7120 B, but not on the deepest path.
  - `telnet_shell` has 12288 B. `uart_shell`, `jtag_shell` and `g_shell` have 20480 B.
  - `ps` shows each slot's `stack_used/stack_size` (`supervisor.c` `duneos_supervisor_list_mem`).
- **Resident cost is RAM, not flash.** On the CardPuter (no PSRAM) an app's `.text`/`.literal` is loaded into the 64 KiB exec pool in RAM (`boards/m5stack-cardputer/ram_budget.yaml` `exec_pool`). `tools/dbt/rambudget.py` `read_app()` counts:
  - "exec" as `.text*`/`.literal*`;
  - "data" as `.rodata*`/`.data*`/`.bss*`;
  - "stack" as the manifest `stack_size`.

  `dbt system size` checks these against the budget. So the ROADMAP's "a few KiB of flash and no new resident RAM" is wrong for this board: every byte of code is resident RAM.
- **Host tests.** `tests/host` already tests the shell's pure headers: `test_shell_run_path`, `test_shell_wait`, `test_shell_bg`, `test_shell_exec_args`, `test_shell_redir_policy`, `test_shell_fd_guard`. Nothing tests the scripting engine itself today.
- **ABI.** None expected. The shell is a userspace `.dap` and every feature here only uses names it already imports (`malloc`/`free`/`open`/`read`/`stat`), so `abi.h`, `symbols.c` and the manifests' `required_abi_version` stay as they are.

## Scope

1. **Positional parameters.**
   - `$1`…`$9`, `$#`, `$@` (also `"$@"`) and `shift [N]`.
   - They are set by a function call, by a script run by name, and by `source FILE ARGS…`.
   - At the interactive top level `$#` is 0.
2. **Functions.**
   - Definition `name() { list; }` (single-line or multi-line) and calls with arguments.
   - `local NAME[=value]` and `return [N]`.
   - The output of a function call can be redirected (`>`, `>>`), piped through the `/tmp` spool, and captured by `$(...)`.
3. **`case WORD in PATTERN[|PATTERN]...) list ;; ... esac`**, with glob patterns.
4. **`\<newline>` line continuation** in scripts and on the interactive line.
5. **Interactive multi-line entry with a continuation prompt.** This covers the four `shell_core` shells and `g_shell`.
6. **Scripts run by name.** A command word ending in `.sh` runs a script:
   - a word with a slash is a path, used as given;
   - a word without a slash is looked up on the `run` path `/bin` → `/sd/bin` → `/sd/apps`.
   - It takes arguments, and `run NAME.sh args` does the same.
7. **One shared interpreter depth bound** covering function calls, `source`/by-name scripts and `$(...)`, sized so the shells' stacks hold it.
8. **Host tests for the new logic.** Docs: an ADR 037 addendum, the user wiki, `help`, ROADMAP and CHANGELOG.

## Acceptance criteria

Unless stated otherwise:

- "Host test X" means a target `X` in `tests/host/Makefile`, built from the shipped sources under `apps/system/shell_core/` (never a copy), and passing under `make -C tests/host test`.
- Interpreter-level checks run the shipped interpreter source with console I/O, the filesystem and child launch stubbed. An external command is a stub that records its argv and prints a scripted line.

**Positional parameters**

- [ ] **AC1 — Setting and expanding parameters.**
  - `f() { echo "$#:$1:$2"; }; f a 'b c'` prints `2:a:b c`.
  - `$1abc` expands to the value of `$1` followed by `abc`.
  - `$10` expands to `$1` followed by `0`.
  - At the prompt, `echo "$#"` prints `0`.
  - Verified by host test `test_shell_script`.
- [ ] **AC2 — `$@` keeps one word per parameter.**
  - `$@` and `"$@"` standing as a whole word expand to one argv entry per parameter: `f() { for a in "$@"; do echo "[$a]"; done; }; f x 'y z'` prints `[x]` then `[y z]`.
  - A command given `"$@"` receives the parameters as separate argv entries; checked through the stub's recorded argv.
  - Embedded in a larger word (`p$@q`), the parameters are joined with single spaces into one word.
  - Verified by `test_shell_script`.
- [ ] **AC3 — `shift`.**
  - `shift` drops `$1`; `shift 2` drops two parameters.
  - `shift N` with N > `$#` sets `$?` to 1 and leaves the parameters unchanged.
  - After the function or script returns, the caller's parameters are back unchanged.
  - Verified by `test_shell_script`.

**Functions**

- [ ] **AC4 — Defining and calling functions.**
  - A definition does not run its body and sets `$?` to 0.
  - A call runs the body with `$?` set to the body's last status, or to `return N`'s N (0–255).
  - `if f; then` branches on that status.
  - Redefining a function replaces the earlier one.
  - The single-line form, and the multi-line form with `{` on the same line or on the next line, are all accepted.
  - Verified by `test_shell_script`.
- [ ] **AC5 — `local`.**
  - A variable declared `local` inside a function has its pre-call value again after the function returns. If it did not exist before the call, it does not exist afterwards (`set` does not list it).
  - Locals are visible to functions the function calls.
  - `local` outside a function prints `local: not in a function` and sets `$?` to 1.
  - When the variable table has no free entry, `local` prints a message and sets `$?` to 1 instead of failing silently.
  - Verified by `test_shell_script`.
- [ ] **AC6 — `return`.**
  - `return` with no argument returns the last status.
  - Inside a sourced or by-name script, outside any function, `return` ends the script.
  - At the interactive top level, `return` prints `return: not in a function or script` and sets `$?` to 1.
  - A `return` inside a loop inside a function ends the function, and no `break`/`continue` leaks out of it.
  - Verified by `test_shell_script`.
- [ ] **AC7 — Lookup order and reserved names.**
  - A function shadows a builtin and a `/bin` command of the same name.
  - Defining a function named `break`, `continue`, `exit`, `return`, `shift`, `local`, `source`, `.` or `set` is refused with a message, sets `$?` to 1, and is not stored.
  - Verified by `test_shell_script`.
- [ ] **AC8 — Capturing a function's output.**
  - With `f() { echo one; ext two; }`, where `ext` is the stub external command:
    - `f > /tmp/o` writes both lines to the file;
    - `f | wc -l`, run through the `/tmp` spool, counts 2;
    - `x=$(f)` sets `x` to `one two` (the existing newline-to-space rule of `$(...)`).
  - An explicit redirect inside the body takes precedence over the outer one.
  - The same holds for a script run by name.
  - Verified by `test_shell_script` (the redirect targets are stub files).
- [ ] **AC9 — Bounded function storage.**
  - Each definition is held on the heap, and only while it is defined.
  - At most `SHELL_FUNC_MAX` (16) definitions and `SHELL_FUNC_BYTES_MAX` (3072) bytes of stored bodies exist at once.
  - A definition over either limit prints `NAME: function table full` and sets `$?` to 1. Existing definitions are kept.
  - Functions defined while a by-name script runs are freed when that script ends. Functions defined at the prompt or by `source` persist.
  - `test_shell_script` counts live allocations through its malloc/free stub and asserts:
    - (a) 0 live allocations added by this work after a session that defined no function and has no pending block;
    - (b) a by-name script that defines functions leaves the live allocation count where it was before it ran.

**`case`**

- [ ] **AC10 — `case` matching.**
  - The word and the patterns undergo `$`-expansion and quote removal. Patterns are matched with the shipped `duneos_globmatch` (`*`, `?`, `[...]`).
  - `|` separates alternatives, and a leading `(` before a pattern is accepted.
  - The first matching item runs. The `;;` of the last item before `esac` may be omitted.
  - No match runs nothing and sets `$?` to 0. Otherwise `$?` is the status of the item's list.
  - Single-line and multi-line forms are both accepted.
  - `case` nests inside `if`/`for`/`while`/functions and contains them.
  - Verified by `test_shell_script`, plus a pure-matcher case table in the same test or in `test_shell_complete`.

**Continuation and multi-line entry**

- [ ] **AC11 — `\<newline>`.**
  - A backslash immediately before a newline, outside single quotes, is removed together with the newline, both in a script and on the interactive line. `\` followed by CR LF counts too.
  - A backslash ending a `#` comment line does not continue the comment.
  - A joined logical statement longer than the statement buffer is refused with `shell: line too long` and `$?` 2, never truncated and run.
  - Verified by `test_shell_complete` (pure) and `test_shell_script`.
- [ ] **AC12 — The completeness check.**
  - A pure function in a header under `apps/system/shell_core/` classifies accumulated input as *complete*, *needs more* or *syntax error*.
  - *Needs more* covers:
    - an open `if`/`for`/`while`/`case` block or `name() {` without its closing `fi`/`done`/`esac`/`}`;
    - a trailing `\`.
  - It handles nesting and quotes as the statement splitter does (a quote does not cross a newline).
  - It is used by the interactive readers and before running a sourced or by-name script.
  - Verified by host test `test_shell_complete`, with at least one case per block kind, per nesting combination of two kinds, a stray `fi`/`done`/`esac`/`}`, and keywords inside quotes and comments.
- [ ] **AC13 — Interactive continuation in the `shell_core` shells.**
  - When the typed line is *needs more*, the shell prints the continuation prompt `SHELL_PROMPT2` (`"> "`) and keeps reading. The block runs once it is *complete*.
  - An empty line or the idle reprint at the continuation prompt keeps the block.
  - Ctrl-C at the continuation prompt discards the whole block, runs nothing, and shows the primary prompt.
  - A block past `SOURCE_MAX - 1` bytes prints `shell: block too long`, is discarded, and sets `$?` to 2.
  - The accumulation buffer is allocated only while a block is pending.
  - Verified by `test_shell_complete` (the accumulate/decide logic, pure) and by the on-board check AC22 for the line editor.
- [ ] **AC14 — Unclosed blocks in scripts.**
  - A sourced or by-name script whose whole text is not *complete* runs no statement.
  - It prints `NAME: syntax error: missing fi|done|esac|}` (the first missing closer) and sets `$?` to 2.
  - Verified by `test_shell_script`.
- [ ] **AC15 — `g_shell` uses the same check.**
  - `g_shell` uses the same completeness function and continuation prompt text: a multi-line `for` typed line by line runs once `done` is entered.
  - Verified by reading the source (`g_shell.c` calls the shared function) and by AC22 on the CardPuter.

**Scripts by name**

- [ ] **AC16 — Lookup.**
  - A command word whose name ends in `.sh` (compared case-insensitively) is a script.
  - With a slash, it is resolved against the cwd as `run` does.
  - Without one, it is looked up in `SHELL_RUN_DIRS` order and `.dap` is never appended. The cwd is not searched.
  - Not found: `NAME: command not found`, `$?` 127.
  - Found but unreadable, or longer than `SOURCE_MAX - 1` bytes (refused, not truncated): `$?` 126 (`SHELL_EXIT_NOEXEC`).
  - `run NAME.sh args` behaves the same.
  - The lookup is a pure function tested in host test `test_shell_run_path`, extended with a fake filesystem.
- [ ] **AC17 — Running a script by name.**
  - The script runs in the shell's interpreter with `$1`… set to its arguments. A `#!` first line is a comment.
  - `exit [N]` inside it ends the script (not the shell) with `$?` N, default the last status. `$?` after the script is its last status.
  - Variables it assigns stay set afterwards (a documented deviation, like `source`).
  - `run -b NAME.sh` and `NAME.sh &` are refused with `run: a script cannot run in the background` and `$?` 1.
  - Verified by `test_shell_script`.

**Bounds, RAM and ABI**

- [ ] **AC18 — One shared depth bound.**
  - Function calls, `source`/by-name scripts and `$(...)` each open one interpreter level. At most `SHELL_NEST_DEPTH_MAX` (3) levels are open below the typed line, which equals the deepest combination today's bounds allow (one `source` plus two `$(...)`).
  - The per-kind bounds `SHELL_NEST_SOURCE_MAX` (1, counting by-name scripts too) and `SHELL_NEST_CAPTURE_MAX` (2) stay.
  - Past any bound the shell prints `shell: nested too deep` and sets `$?` 1, without crashing.
  - Every new limit (`SHELL_NEST_DEPTH_MAX`, `SHELL_FUNC_MAX`, `SHELL_FUNC_BYTES_MAX`, `SHELL_PROMPT2`) is a named macro in a header under `apps/system/shell_core/`. No bare numeric limit is introduced in `.c` code.
  - Verified by `test_shell_wait` (extended) and `test_shell_script`: a recursive function stops at depth 3 with that message.
- [ ] **AC19 — Stack.**
  - The ADR 037 addendum gives the `-fstack-usage` frame sum of the deepest admissible path at every bound's maximum, for the Xtensa `usb_shell` build. That sum leaves at least 512 B under `usb_shell`'s `stack_size`.
  - `usb_shell` `stack_size` ≤ 12288 B (today 11264). `telnet_shell` stays ≤ 12288 B. No shell manifest's `stack_size` grows by more than 1024 B.
  - A new pytest `tools/dbt/tests/test_shell_script01.py` reads the five shell manifests from the git index and asserts these ceilings.
- [ ] **AC20 — Resident cost** of `usb_shell` built for `m5stack-cardputer`, measured with `rambudget.read_app` (as printed by `python3 tools/dbt.py system size` for `cardputer-full`) on `origin/main` and on the branch, both sets of figures in the PR description:
  - exec grows by at most 5120 B;
  - data grows by at most 768 B, of which `.data` + `.bss` grow by at most 64 B;
  - stack as in AC19;
  - `dbt system size` passes for `cardputer-default`, `cardputer-full`, `cardputer-net`, `cardputer-release` and `t-embed-release` with no new `known_shortfalls` entry;
  - `dbt system check` passes for `cardputer-release` (sysbin block margin).
- [ ] **AC21 — Build, gates and ABI.**
  - `python3 tools/dbt.py buildall` succeeds, including the `symcheck` import check, for all five shells.
  - `python3 tools/dbt.py test` passes.
  - `git diff origin/main --stat` shows no file under `kernel/`, `arch/`, `lib/`, `libdune/` or `sdk/`, and `DUNEOS_ABI_VERSION` in `abi.h` is unchanged.

**On the board and docs**

- [ ] **AC22 — On-board checklist** (post-merge or pre-merge per the owner's merge policy; recorded in ROADMAP §6).
  - **Setup.**
    - The CardPuter runs `cardputer-full` over CDC `usb_shell`. The T-Embed runs `t-embed-release`.
    - A new `boards/m5stack-cardputer/etc/script01.sh` of at most 3071 bytes, a self-checking script printing `PASS`/`FAIL` per feature, is copied to `/sd/bin/` (MTP on the T-Embed).
  - **Checks:**
    - (1) `script01.sh a 'b c'` prints only `PASS` lines and `$?` is 0.
    - (2) A multi-line `for`/`case`/function typed at the prompt shows `> ` and runs on its closer.
    - (3) Ctrl-C at `> ` discards the block.
    - (4) The deepest path runs and is refused cleanly one level deeper: a function calling a function that runs `$(...)` of a by-name script…
    - (5) After (4), `ps` shows `usb_shell` `stack_used` < `stack_size` − 512.
    - (6) `free` after the run shows internal free RAM within 1 KiB of the value before it.
    - (7) No stack-overflow or end-of-stack watchpoint report in `klog`.
    - (8) On the CardPuter only, a multi-line `for` in `g_shell`.
- [ ] **AC23 — Docs.**
  - `docs/adr/037-shell-scripting.md` gains a dated SCRIPT-01 addendum with:
    - the features;
    - the deviations (variables of a by-name script persist; no word splitting except `$@`; quoted `case` patterns still glob);
    - the bounds by macro name and value;
    - the AC19 stack sum.
  - The "Still out: `case`… continuation… `\<newline>`" sentence is corrected in the same edit.
  - The user wiki covers the new syntax, either in a new `docs/user/shell-scripting.md` listed in `mkdocs.yml` or in `docs/user/running-apps.md`, and passes `test_wiki_is_product_docs.py` (no ticket IDs).
  - `cmd_help` lists positional parameters, functions/`local`/`return`, `case`, `shift` and `NAME.sh`.
  - The ROADMAP SCRIPT-01 item is ticked with its board-run row in §6, and its "no new resident RAM" claim is corrected to say exec is RAM on the CardPuter.
  - `CHANGELOG.md` has an entry.

## Out of scope

- `&`, `jobs`/`wait`, `( … )` subshells and streaming pipelines with function or script stages (SCRIPT-04). A function or script stage uses the `/tmp` spool.
- `${10}` and up, `$0`, `$*`, `set --`, `unset`/`unset -f`, `function` keyword syntax, brace groups `{ …; }` outside a function definition, `;&`/`;;&` fall-through.
- Continuation after a trailing `|`, `&&` or `||`, and quotes spanning newlines.
- Ctrl-C aborting a whole script or loop (today it stops the running child only), tab completion of `.sh` names, and changes to `source`'s truncation or to `exit` at the prompt or in a sourced script.
- Any kernel, loader, HAL, libdune, SDK or ABI change, and any bspgen-generated file.
- SCRIPT-02/03 (Berry/Lua, MicroPython).

## Risks

- **LEG-37 stack overflow.** Functions recurse through `run_script` → `ctrl_exec` → `run_andor`, and each level today costs about 2.6 KiB (ADR 059 frame sizes, of which `run_script`'s `stmts[192]` is 768 B). Adding levels without shrinking frames, or adding locals or saved parameters to those frames, overflows 11264 B silently and corrupts the adjacent heap.
  - AC18 keeps the admissible depth equal to today's.
  - AC19 requires the summed proof.
  - AC22 requires the board high-water check.
  - `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is armed.
- **RAM.** Exec is resident RAM in the CardPuter exec pool, so code size is the main cost; help strings and messages count as data.
  - Function bodies and the pending-block buffer sit on the kernel heap (`usb_shell` declares no `heap_size`), about 55 KiB free next to WiFi. This is bounded by AC9 and AC13.
  - The heap-pointer `read()` EFAULT trap (ADR 059, `read_script`) applies to any new read into a heap buffer.
- **`read_line` returns 0 for both Ctrl-C and the idle reprint.** If continuation cannot tell them apart, it either loses blocks every 5 s or never discards them (AC13).
- **Splitter interactions.**
  - `;;` versus the `;` splitter, `)` in `case` items, and `}` / `name()` detection must not change the meaning of existing scripts.
  - `boards/m5stack-cardputer/etc/selftest.sh` must still pass; it is part of AC22's run.
- **The `$1abc` / `$10` reparse** changes the expansion of any existing script that used names starting with a digit. None are assignable today (`assign_split` requires a letter), so the risk is low.
- **Output capture of function bodies** routes the bins they spawn to the outer sink. A mistake there can recurse into `file_sink` (the `s_in_sink` guard) or leave an fd open (SHELL-02).
- **Five consumers.** `jtag_shell`, `uart_shell`, `telnet_shell` and `g_shell` are not board-run (ADR 059); `g_shell` has its own loop and no Ctrl-C.
- **Host test.** Compiling the shipped interpreter on the host needs stubs for the duneos externs (`duneos_child_*`, `duneos_loader_*`, `duneos_supervisor_*`, `sh_write`). If a stub hides real behaviour, the host test passes while the board fails. AC22 covers this.

## Decided questions (owner took every default, 2026-12-18)

- Q1 — **Depth bound.** Options:
  - (a) one shared `SHELL_NEST_DEPTH_MAX` = 3, equal to today's deepest admissible combination, so no stack growth is needed;
  - (b) a separate function-depth bound of 4 or more, with a bigger stack;
  - (c) a deeper shared bound paid for by smaller frames.

  Default: (a). It holds RAM flat and is decidable now; it can be raised later with a board-measured sum.
- Q2 — **Scope of a by-name script.** Options:
  - (a) it shares the shell's variables, like `source`;
  - (b) it snapshots and restores the variable table (about 2.6 KiB transient);
  - (c) variables are shared but functions it defines are dropped.

  Default: (c), as in AC9 and AC17. It costs no RAM and leaves nothing on the heap after a script; the variable leak is a documented deviation.
- Q3 — **`exit` inside a by-name script.** Options: end the script, or end the shell as POSIX `.` would.

  Default: end the script with its status (AC17). Ending a resident console from a script is never wanted on these boards. `source` and the prompt keep today's behaviour.
- Q4 — **Scripts that are too long or have unclosed blocks.** Options: truncate and run (today's `source`), or refuse.

  Default: by-name scripts are refused (126) when too long. Both `source` and by-name scripts are refused (2) when a block is unclosed (AC14), because running half a script is worse than running none. `source`'s truncation is unchanged.
- Q5 — **Function output capture** (AC8). Options: include it now, or defer it to SCRIPT-04.

  Default: include it. `x=$(f)` is how a function returns a value, and without it functions are of little use.
- Q6 — **Quoted `case` patterns.** Options: POSIX (quoted metacharacters are literal), or quote removal only.

  Default: quote removal only, documented as a deviation. It keeps the matcher on the shipped `duneos_globmatch`; literal `*` patterns are rare.
- Q7 — **Continuation in `g_shell`.** Options: include it, or limit continuation to the serial shells.

  Default: include it (AC15). It reuses the same pure function, and ADR 037 names `g_shell` multi-line accumulation as part of this work.
- Q8 — **Where the board script lives.** Options: extend `selftest.sh` (2324 B today, close to the 3071 B limit), or add a new file.

  Default: a new `boards/m5stack-cardputer/etc/script01.sh` of at most 3071 B, copied to `/sd/bin` for the by-name test.
- Q9 — **Resident-cost ceilings** (AC20: exec +5120 B, data +768 B, `.data`/`.bss` +64 B, stack ≤ 12288 B).

  Default: these values. They are sized for the listed features on Xtensa, and they keep every profile's `dbt system size` margins. If a ceiling is missed, the Builder reports the gap instead of raising it.
