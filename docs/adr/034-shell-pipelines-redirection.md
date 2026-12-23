# ADR 034 — Shell pipelines & redirection (`|`, `>`, `>>`, `<`)

**Status:** Accepted (Model A) · 2026-06-13 — Model B (threaded streaming) deferred

## Implementation note (2026-06-13)

Shipped **Model A** in [shell_cmds.c](../../apps/system/shell_core/shell_cmds.c):
`run_pipeline` splits a statement on top-level `|`, runs each stage serially, and
feeds each stage's output file to the next. A stage's stdout goes to a sink — the
terminal (`stream_sink`), a `>`/`>>` file, or a `/tmp/.pipeN` scratch — via
`duneos_loader_run_captured_streamed` for bins and a redirectable `sh_emit` for
builtins. **Stdin is supplied as a trailing file argument** (our text tools all
take file args), which sidesteps fd-0 redirection entirely. Redirect/scratch fds
are forced ≥ 3 so they never collide with the loader reopening `/dev/shellpipe`
at fd 1. Glob (`*`/`?`/`[..]`) expansion landed alongside, in the tokenizer.
Model B and `$(...)` remain future work.

## Context

`exec_line` ([shell_cmds.c](../../apps/system/shell_core/shell_cmds.c)) splits a
line on spaces and runs exactly one command. There is no `|`, `>`, `>>`, `<`.
That caps the toolset: `grep`, `wc`, `sort`, `uniq`, `cut`, `tr`, `tee`, `head`,
`hexdump`, `find` are only worth shipping when their output can flow into one
another and into files (see [docs/cli-audit-2026-06.md](../cli-audit-2026-06.md),
Tier B). It also means no `cmd > file` to capture output and no `cmd < file` to
feed input.

Streaming captured output ([[ADR-032]]) already introduced the key primitive: a
command's stdout is a **sink** (`/dev/shellpipe` → callback), not a fixed device.
A pipeline is "make stage A's sink be stage B's stdin."

## Decision (proposed)

Teach the shell to parse and run pipelines and redirections, reusing the sink
mechanism and tmpfs, with **no MMU, no `fork`, no real `pipe()` kernel object**.

### Parsing

Split the line into pipeline **stages** on `|`, then per stage strip trailing
`> file` / `>> file` / `< file` redirections before arg tokenisation. Quoting
(`"…"`) is a prerequisite so filenames/patterns with spaces survive — fold in a
minimal quote pass here.

### Execution model (no fork)

Captured bins run synchronously in the shell's task and return when done, so a
classic concurrent pipe (both ends live) isn't available without threads. Two
viable models:

- **A. Serialized via tmpfs (recommended first).** Run stage 1 with its sink
  writing to a tmpfs scratch file; run stage 2 with stdin bound to that file and
  its sink to the next scratch file; …; the last stage's sink is the shell's real
  output (or the `>` file). Simple, deterministic, no concurrency; cost is each
  inter-stage buffer hits tmpfs (heap-backed, freed immediately after). Fine for
  the short outputs a shell pipeline actually moves.
- **B. True streaming via a stage thread.** Spawn stage 1 on its own task writing
  into a `xStreamBuffer`; stage 2 reads it as stdin. Unbounded + concurrent, but
  needs a per-stage task and the captured-app contract loosened. Defer until a
  pipeline genuinely needs liveness (e.g. `klog -f | grep`).

Start with **A**; it covers `ls | grep .dap`, `cat f | wc`. Add **B** only for
the follow case.

### Redirection

- `>` / `>>`: bind the final stage's sink to a tmpfs/SD/flash file opened
  `O_WRONLY|O_CREAT|O_TRUNC` / `O_APPEND` instead of the shell output.
- `<`: bind stage 1's stdin (fd 0) to the file. Requires bins to read stdin — a
  new convention (`cmd -` / no-operand reads fd 0).

### stderr

Reserve **fd 2** for diagnostics and route it to the shell output even when fd 1
is redirected, so `cmd > out.txt` doesn't bury error messages in the file. Bins
migrate `duneos_bin_err` to fd 2 ([[ADR-033]]).

## Consequences

- Unlocks the entire Tier-B text-processing toolset and output capture — the
  shell starts to feel like a real one.
- Model A is small and safe: it's a loop over stages with sink rebinding, reusing
  `/dev/shellpipe` and tmpfs; no new kernel object.
- Needs a quoting pass and a stdin-reading convention for bins — both modest but
  touch the parser and several tools.
- Model B (threaded streaming) is a later, opt-in addition for live follows.
- fd 2 routing is a small loader/devfs change (a second sink, or a fixed
  `/dev/kmsg`-style target).

## Alternatives considered

- **Status quo (one command per line).** Rejected: permanently caps the toolset;
  the user explicitly wants a modern shell.
- **Real `pipe()` + `fork()`.** No MMU, no process model; out of scope and
  unnecessary for a single-task captured-bin design.
- **Only redirection, no pipes.** Half the win; pipes are the bigger usability
  unlock and fall out of the same sink rebinding.

## Addendum — chunked tmpfs storage (TMPFS-01)

Model A serializes every pipe through a tmpfs file, and `tmpfs_write` grew each
file with one `realloc` of the whole buffer. On the no-PSRAM CardPuter the
largest free internal block is about 31 KiB, so no pipe could pass that size:
`cat i2cscope.dap | wc -c` stopped at 29480 of 102184 bytes, and the realloc
(old plus new size live at once) pushed the internal low-water mark to 620 B.

A tmpfs file is now a singly linked list of 2 KiB chunks (`tmpfs_store.h`, pure
logic, host-tested). Growth appends a chunk and copies nothing; the largest block
a file requests is one chunk. Overhead is one pointer per chunk plus the heap's
block header; a small file costs one chunk. A write that cannot get a chunk
returns the bytes it wrote (`ENOSPC` if none) and leaves the file readable up to
its size.

Floor: a chunk is refused with `ENOSPC` when the free size of the heap the chunks
live in would fall below `CONFIG_DUNEOS_TMPFS_RESERVE_KB` (default 32 since
TMPFS-02, minimum 8). One exception since SHELL-ARGS-01: the first chunk of the
shell's exec-args file may be taken below the reserve while the heap keeps 8 KiB
([ADR 059](059-shell-spawn-and-wait.md), addendum).
Chunks are allocated through the OSAL `OSAL_MEM_EXTERNAL` class: PSRAM on PSRAM
boards, internal RAM otherwise. `bin/cat` and the shell's `>`/`>>` path now
report a failed write instead of dropping it.

## Addendum — a failed write never strands the shell (TMPFS-02)

Board run 3 on the CardPuter: `cat i2cscope.dap | wc -c` filled `/tmp` to the
floor, the shell still started `wc`, and `wc` could not load; a failed
`cat x > /tmp/big` left the half file in place, after which every external
command, `rm` included, failed with `load failed`.

The owner accepted that on a no-PSRAM board a pipe is capped by free RAM and the
overflow is reported, not removed. Rules that make the cap safe:

- A stage whose write fails ends the pipeline: later stages do not start, the
  scratch files are unlinked, the diagnostic prints once, `$?` is non-zero.
- A failed `>` into `/tmp/` unlinks the target; a failed `>>` truncates it back
  to its size before the command (`ioctl(fd, TMPFS_IOC_TRUNCATE)`, as the ABI
  has no `ftruncate`). One line says so. Targets outside `/tmp` keep POSIX
  behaviour.
- The reserve default is 32 KiB so the largest `/bin` command (`iw`, about
  25 KB of loader allocations by the board-run calibration) still loads after
  `/tmp` has filled up to it. The largest CardPuter pipe drops from about
  38 KB (passed on board run 3 at the 8 KiB reserve) to about 24 KB (55.8 KB
  free after boot minus the 32 KiB reserve, derived in the Kconfig help).

The decisions live in `apps/system/shell_core/shell_redir_policy.h` (host-tested).
Streaming pipelines (threaded model, no scratch file) remain future work.

## Cross-references

- [[ADR-032]] — streaming output / `/dev/shellpipe` (the sink this builds on).
- [[ADR-033]] — CLI conventions (operands, stdin reading, fd 2 for errors).
- ADR 016 — captured-app exit (Model B would relax the captured contract).

## Addendum — SHELL-SPAWN-01: streaming for plain `/bin` pipelines (2026-12-15)

Model A (serial, through `/tmp`) remains for pipelines that mix a builtin, an expanded command word, a middle redirection or more than four stages. Every other pipeline now runs its stages together, each as a child task joined to the next by a 512 B buffer, so `klog | grep x` no longer needs the whole dump in `/tmp` ([059](059-shell-spawn-and-wait.md)). The threaded model this ADR sketched is delivered for that case.

## Addendum — stderr is a second stream (2026-12-22)

A foreground child's fd 2 no longer shares fd 1. The supervisor routes it to its own relay
(`duneos_child_wait_err` drains stdout to one sink and stderr to another; `duneos_child_wait` is
the old call with no stderr sink, which merges both). By default stderr reaches the console and is
not captured by `>` or a pipe. `2>` and `2>>` send it to a file, `2>&1` merges it with stdout
with POSIX ordering (`> f 2>&1` both to the file, `2>&1 > f` errors stay on the console). `1>`,
`1>>` and `0<` are synonyms of `>`, `>>`, `<`; any other `N>`, `N<` or `N>&M` is refused with
`shell: unsupported redirection 'N>'` and status 2 before anything runs. A built-in's own messages
stay on the console and a background job refuses `2>`. ABI 18. A foreground child's fd 1 and fd 2 now reach the console in write order, through a bounded order log of 16 runs.

## Addendum — O_TRUNC keeps the first chunk (RAM-02)

With WiFi up, free internal RAM on the CardPuter sits under the chunk threshold
(`sizeof(tmpfs_chunk_t)` + the reserve), so a file that had just been truncated could not get
a chunk back: `/tmp/state/wifi_scan` was created empty, `write` returned `ENOSPC`, and
`iw scan` timed out. `open(O_TRUNC)` now resets the file (`tmpfs_file_reset`): it releases every
chunk but the first, zeroes that one and sets the size to 0, so a rewrite of up to
`TMPFS_CHUNK_DATA` bytes allocates nothing. `unlink` still releases everything, and a new file
is still refused below the reserve. `TMPFS_IOC_TRUNCATE` is unchanged (0 releases all). Cost: a
file truncated and never rewritten holds 2 KiB until unlinked; pipes are unlinked.

## Addendum — RAM-05: the first chunks of /tmp come from a fixed pool (2026-12-23)

On an ESP32-S3 with a 16 KB data cache (the CardPuter) `/tmp` owns 16 KB of cache-backed RAM that the allocator never sees: a pool of 8 chunks of 2048 B (`chunk_pool.h`). `tmpfs_chunk_new` takes a pool chunk first, which never consults the reserve or the exec-args floor (it is not heap), and goes on to the heap under the unchanged reserve rules when the pool is empty, then returns `ENOSPC` as before. Each chunk goes back to where it came from. The pool is reached only from `vfs_tmp.c`, under the tmpfs mutex, by task code copying bytes: never by an interrupt, a driver or a DMA transfer, because the memory faults during a flash write. `/tmp` keeps its 16 files and gains up to 16320 B of data capacity. Boards with no such region have no pool and behave exactly as before.
