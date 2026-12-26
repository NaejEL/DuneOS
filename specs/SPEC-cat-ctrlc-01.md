# SPEC — CAT-CTRLC-01: a line discipline in the kernel for the console and the serial shells

Status: APPROVED (owner, 2026-12-25: option A, the line discipline in the kernel; Q1 and Q2 take their defaults until the owner says otherwise)
Blocking questions: none
Priority: 1
Files scope: specs/SPEC-cat-ctrlc-01.md, kernel/duneos_kernel/src/tty/**, kernel/duneos_kernel/include/duneos/tty.h, kernel/duneos_kernel/include/duneos/termios.h, kernel/duneos_kernel/include/duneos/platform.h, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/libdune.h, kernel/duneos_kernel/include/duneos/child_table.h, kernel/duneos_kernel/src/child_table.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/section_classes.txt, kernel/duneos_kernel/src/drivers/termios_dev.*, kernel/duneos_kernel/src/drivers/drv_uart.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_cdc*.c, kernel/duneos_kernel/CMakeLists.txt, platform/esp_idf/duneos_entry/**, arch/xtensa_esp32s3/hal/hal_uart.c, kernel/duneos_kernel/include/duneos/hal_uart.h, apps/system/shell_core/**, apps/system/uart_shell/**, apps/system/jtag_shell/**, apps/system/usb_shell/**, apps/system/bin/{ping,tail,logread,passwd,cat,head,wc}/**, tools/dbt/qemu_shell.py, tools/dbt/posix_profile.yaml, tools/dbt/tests/**, tests/host/**, tests/board/cat-ctrlc-*.yaml, docs/adr/**, docs/dev/**, docs/user/**, docs/qemu-test-bench.md, project/**, ROADMAP.md, CHANGELOG.md, CLAUDE.md, .github/workflows/ci.yml, .knowledge/**
Depends on: HAL-LL-01 LL-6 (`factory/hal-ll-06`) merged into train/4. Its UART driver and console path are the base.
Delivered when: each stage is its own cycle and its own merge. A stage is delivered when the verifier approves, CI is green, and its headless board runs pass before the merge (LEG-37). First cycle: stage 1.

## Context

Owner decision, 2026-12-25 (option A): the kernel recognises Ctrl-C and stops the foreground program whoever reads, and Ctrl-D ends the input. Linux does this in its line discipline, `n_tty`. DuneOS stores the terminal flags and applies none (`termios.h:23-29`, `termios_dev.c:114-116`).

**The defect.** On `uart_shell` two tasks take bytes from one receive ring:
- the shell, `sh_poll_ctrl_c()` on `/dev/uart0` (`shell_core.c:93-100`), called between waits on the child (`shell_cmds.c:825`);
- the child's `read` of fd 0, which `vfs_esp.c` `pt_read` serves from the same ring (`duneos_hal_uart_console_read`, `hal_uart.c:339-366`).

Whoever wakes first takes the byte. `cat` with no file can swallow the Ctrl-C and everything after it. The M5Stack Core has no other shell, so only a reset recovers it.

### Which terminal each shell and its children have today

| Shell | Shell reads | Child's fd 0 | Ctrl-C today |
| --- | --- | --- | --- |
| `uart_shell` (M5 Core, KinCony, QEMU) | `/dev/uart0` | the same line, through `/dev/console` | a race with the child |
| `jtag_shell` (Guition, USB mode B only) | `/dev/usbserjtag`, else `/dev/secondary` (`jtag_shell.c:35-36`) | **null device, end of file at once**: `CONFIG_ESP_CONSOLE_NONE=y`, and ESP-IDF's secondary console is write-only (`stdio_vfs.c:412-432`, `nullfs.c` `vfs_null_read`) | none: `SHELL_CONSOLE_BLOCKS` (`jtag_shell.c:19`, `shell_core.c:95`) |
| `usb_shell` (CardPuter, T-Embed, Guition) | `/dev/ttyGS0` | null device, end of file at once | works: only the shell reads |
| `telnetd` | its socket | the kernel's console: null on the CardPuter, **the serial line on a UART board** | works: only the shell reads the socket |
| `g_shell` | `/dev/input/event0` (`g_shell.c:216`) | the kernel's console | none: `sh_poll_ctrl_c` returns 0 (`g_shell.c:86`) |
| `sh` (script interpreter) | nothing (`sh.c:43`) | as its parent shell's children | the parent shell stops it |

A child's fd 1 and fd 2 do not reach the terminal directly. The kernel relays them to the shell, which writes them (`supervisor.c:3415-3462`). Captures, pipes and `>` depend on this, so it does not change.

### Other facts the design rests on

- **A blocked console read does not see a stop.** `duneos_hal_uart_console_read` loops on a 100 ms semaphore and never looks at the request, so `kill` of a `cat` is always forced after 1.0 to 1.5 s (ADR 060).
- **ESP-IDF's JTAG read blocks for ever while holding a lock** (`usb_serial_jtag_vfs.c:242-247`, `portMAX_DELAY`). Read from the code, not run: a reader deleted there leaves the lock taken, and the next shell on that port never reads again.
- **Three commands read fd 0 themselves to look for 0x03:** `ping.c:48`, `tail.c:67`, `logread.c:107`. They eat typed-ahead text. They also set `O_NONBLOCK` on fd 0 and restore it only when they end by themselves. The flag belongs to the shared console (`uart_vfs.c`), so after a Ctrl-C the next `cat` ends at once.
- **A Ctrl-C does not end a loop on a board without PSRAM.** Only `break` and `continue` end one (`loop_stops`, `shell_cmds.c:3204`). `while true; do sleep 1; done` starts the next `sleep`. With PSRAM the loop runs in `sh`, which the Ctrl-C stops whole.
- **A job can read the shell's input.** `cat &` on `uart_shell` reads fd 0 like a foreground command.
- **Echo today:** the shell's line editor echoes at the prompt (`refresh_line`, `shell_core.c:181`). Nobody echoes for a child.
- **Raw readers.** `rx` and `rb` open `$TTY`, clear `ISIG` with `cfmakeraw`, set VMIN 0 and VTIME 1, and flush (`xym_tty.c:21-32`). `passwd` reads the shell's own descriptor, lent through `/tmp/.tty.<pid>` (`shell_tty.h`), and the shell does not poll meanwhile. `companion` reads fd 0 once, for "yes" (`companion.c:356`); its transfer does not use the terminal. `edit` and g_shell's keyboard use input events.
- **The foreground child is already known.** ADR 059's child records hold the parent and a `background` mark (`child_table.h`). There are no process groups (ADR 066).
- **M5 Core code memory:** `uart_shell` + `battery_daemon` + `bala` leave 264 B spare in the pool (`boards/m5stack-core/ram_budget.yaml:17`).

## Scope

### Design

1. **Where it lives.** A pure unit, `kernel/duneos_kernel/src/tty/n_tty.c`: bytes and a `struct termios` in; bytes, an "interrupt" and an "end of input" out. It has no driver, RTOS or SDK call, so the host tests compile it as shipped. A thin kernel layer beside it holds one *terminal*: its input queue (256 B), its termios, its owner. Drivers only give bytes: the UART through `hal_uart.h`, the JTAG port through one platform function that never blocks inside ESP-IDF, and later the CDC driver.

2. **The shell owns the terminal by asking.** `ioctl(fd, TIOCSCTTY, 0)` on the shell's device makes it the shell's controlling terminal. A second claim by another program gets `EPERM`. The kernel releases the terminal when the owner ends, however it ends. **With no owner, a line is transparent:** nothing is interpreted, as today. Data ports (`/dev/uart1`, a radar, `nfc_bridge` once `usb_shell` is stopped) and old shell binaries do not change.

3. **Who is in the foreground.** The running children of the owner that are not jobs, and their own non-job children. The kernel derives this from ADR 059's records. A pipeline is all its stages. A job and what it started are never in it. A program started by `start-stop-daemon` has no record and is outside.

4. **When a byte is examined.** Always in a task, never in an interrupt, at one of two moments:
   - when a program reads the terminal;
   - when the owner waits for a child: `duneos_child_wait*` looks at the terminal at least every 100 ms.

   So Ctrl-C works whether or not the child reads. The interrupt handler of LL-6 does not change: it takes no lock, touches no heap and learns no new rule. With `ISIG` off the owner's wait does not touch the line at all.

5. **What Ctrl-C does** (`ISIG` set, byte equal to `c_cc[VINTR]`). The byte is removed, and the input received before it is dropped unless `NOFLSH` is set, as on Linux. Then:
   - a foreground exists: each of its programs gets SIGINT as a stop request (ADR 060, 064), status 130, completed at its next safe point and forced after the grace period;
   - no foreground, but the owner is blocked in a wait (the `wait` built-in): that wait returns `-EINTR` and the job goes on;
   - otherwise the shell is at its prompt: the byte is given to the line editor, which already handles it.

6. **A read of the terminal is a safe point.** It holds no driver or SDK lock while it waits, runs outside any kernel section, and returns `EINTR` within 100 ms of a stop.

7. **A full queue never hides Ctrl-C.** With `ISIG` set, excess bytes are dropped but still examined. With `ISIG` off, the present flow control stays, so transfers lose nothing.

8. **A child's fd 0 is its shell's terminal.** The kernel's existing route for fds 0 to 2 (`duneos_supervisor_child_stdio`) sends it there, for `read`, `ioctl`, `fcntl`, `select` and `poll`. `<`, a pipe or a file action still wins. A child whose shell has no terminal gets end of file, so a command typed in telnet no longer steals the serial line. `O_NONBLOCK` set on fd 0 belongs to that child and ends with it.

9. **A job cannot read the terminal.** Its read returns `-1`/`EIO`. Linux stops such a job with SIGTTIN and gives `EIO` when it cannot be stopped; DuneOS has no stopped state.

10. **Ctrl-D and lines (stage 2).** While a command runs, the shell sets `ICANON | ECHO | ECHOE | ECHOK | ISIG | ICRNL`; at the prompt it sets its editor mode, as bash does. In `ICANON` a read returns one line, `VERASE` and `VKILL` edit it, and `VEOF` ends the input: on an empty line the read returns 0. A line holds 255 characters. The kernel echoes as the bytes are examined; the line editor keeps its own echo.

### Interface changes, all of them

| Change | Linux counterpart | Stage |
| --- | --- | --- |
| `TIOCSCTTY` (0x540E) on `/dev/uart*`, the JTAG port, then `/dev/ttyGS0` | same name and number | 1, 3 |
| `ISIG`, `VINTR`, `NOFLSH`, `ICRNL` applied on an owned terminal | same | 1 |
| `ICANON`, `ECHO`, `ECHOE`, `ECHOK`, `VEOF`, `VERASE`, `VKILL` applied | same | 2 |
| fd 0 of a shell's child is that shell's terminal | same | 1 (uart, jtag), 3 (usb) |
| a job reading the terminal gets `EIO` | `EIO`, without SIGTTIN | 1 |
| `duneos_child_wait*` may return `-EINTR` to a terminal's owner | `wait()` and `EINTR` | 1 |

**Not added:** `tcsetpgrp`, `TIOCSPGRP`, `TIOCGPGRP` and `tcgetsid`. They name process groups, which DuneOS does not have; the kernel derives the foreground instead. Also absent: `VQUIT`, `VSUSP`, `VLNEXT`, `VWERASE`, `IXON`, `/dev/tty`. Each is listed as a deviation in `termios.h`.

No exported symbol and no struct changes, so `DUNEOS_ABI_VERSION` stays at 22 (`docs/dev/abi.md`, "ioctls on existing nodes").

**Kept deviation:** a read of a device node (`/dev/uart0` by name) still returns 0 bytes after 100 ms of silence. Only fd 0 of a child blocks.

### Stages

1. **Ctrl-C on `uart_shell` and `jtag_shell`.** Points 1 to 9.
   - Both shells claim their line and stop polling it while a command runs.
   - `ping`, `tail -f` and `logread -f` lose their private look at fd 0. `ping` catches SIGINT so it still prints its statistics.
   - A Ctrl-C that stops a command also ends the list or loop it was in (`a; b`, `for`, `while`, `source`), as in bash.
2. **Ctrl-D and line input on the same two shells.** Point 10. `passwd` turns `ECHO` off on the terminal it was lent and restores it.
3. **`usb_shell`.** The CDC port becomes a terminal: same Ctrl-C and Ctrl-D, and a command with no file reads the keyboard instead of ending at once (Q1).
4. **Later, its own spec: pseudo-terminals** (`/dev/ptmx`, `/dev/pts/<N>`) for `telnetd` and `g_shell` (Q2). A socket and a keyboard have no line driver, so the program that receives the keys must feed a kernel terminal, as Linux's telnetd and terminal emulators do. `g_shell` also needs a key mapping: the CardPuter keyboard sends Ctrl as a separate key event (`KEY_CTRL` 0x80). Until then `telnetd` keeps polling its socket for Ctrl-C.

### Memory budget

- One terminal is reserved statically, at most 384 B with its queue. A shell's claim therefore cannot fail for lack of memory. The shells of stages 1 and 3 give back their 260 B type-ahead buffer (`shell_wait.h:42-47`).
- No new task, no heap in the read path, nothing in IRAM.
- `uart_shell` must not grow in the M5's program memory.

### Alternatives refused

- **Examine bytes in the UART interrupt.** It reacts a few milliseconds sooner, but it needs a message from the interrupt to the supervisor, changes the interrupt code of the M5's only door, and cannot serve the JTAG port, whose interrupt handler is ESP-IDF's.
- **A dedicated terminal task.** Its stack costs more than everything else here.
- **The shell feeds the child its bytes.** The shell stays in the path, and a shell that is busy still blocks the child's input.

## Acceptance criteria

### Stage 1
- [ ] AC1 — `tests/host/test_n_tty.c` compiles the shipped `n_tty.c` and checks: VINTR with `ISIG` on and off; another VINTR character; flush before it and `NOFLSH`; bytes after it kept in order; `ICRNL`; 0x03 passed as data with `ISIG` off; a full queue that still reports a later VINTR. A test proves the unit includes no ESP-IDF, FreeRTOS or `osal.h` header.
- [ ] AC2 — `tests/host/test_tty_session.c`, over the host OSAL and a fake driver, checks:
  - a reading child, a child that never reads, a pipeline of four, and a grandchild all get SIGINT;
  - a job does not get it, and its read returns `EIO`;
  - a stop ends a blocked read with `EINTR` within 100 ms;
  - a second claim returns `EPERM`, and the terminal is free once its owner is reaped;
  - with no owner, every byte value 0 to 255 passes unchanged;
  - a child whose shell has no terminal reads end of file.
- [ ] AC3 — Same suite: a Ctrl-C typed while the child is being loaded stops that child. A Ctrl-C during `wait` returns `-EINTR` and the job is still running.
- [ ] AC4 — Same suite: a reader deleted at any wait leaves the terminal usable by the next reader (100 runs). The allocator count over 1000 reads is 0.
- [ ] AC5 — Same suite: `O_NONBLOCK` set by a child on fd 0 is not seen by the shell or by the next child. `select` and `poll` on fd 0 report the terminal.
- [ ] AC6 — `test_shell_tty.c`, updated: the shell reads no console byte while a command runs. A list, a `for`, a `while` and a `source` end at the first command stopped by Ctrl-C. `$?` is 130 and `^C` is printed once.
- [ ] AC7 — `git grep` finds no comparison with `\x03` in `apps/system/bin/ping`, `tail` and `logread`. A host test shows `ping` prints its statistics on SIGINT.
- [ ] AC8 — `python3 tools/dbt.py test --qemu` drives the real `uart_shell` (`tools/dbt/qemu_shell.py`, with `sleep`, `wc` and, on the PSRAM bench, `sh` added). Each step ends at a prompt within 3 s:
  - `cat`, some text, Ctrl-C, `echo $?` prints 130, 20 times in a row;
  - `sleep 100`, 4000 bytes, one second, Ctrl-C;
  - `cat | wc`, Ctrl-C;
  - `while true; do sleep 1; done`, Ctrl-C;
  - `sleep 60 &`, `cat`, Ctrl-C: `jobs` still shows it running;
  - `cat &`, then `echo ok` typed whole and answered `ok`;
  - `echo ahead` typed during `sleep 3` runs after it.
- [ ] AC9 — The existing QEMU steps still pass unchanged: `rb` of 5000 and 70000 B at 460800 and 115200 with equal digests, `stty`, `tail -f`. One transferred file contains 0x03, 0x04, 0x0D, 0x11, 0x13, 0x15 and 0x7F.
- [ ] AC10 — JTAG port: a host test over fakes of the ESP-IDF calls shows that DuneOS never calls a read of that port with an unbounded wait, and that a deleted reader does not block the next one.
- [ ] AC11 — Budget, in the PR against the merge base:
  - the terminal's static data is at most 384 B (`nm`);
  - `uart_shell`'s bytes in the program pool are not higher, and `python3 tools/dbt.py system size --profile m5stack-core-default` passes;
  - no new IRAM symbol, and `test_ram02_static_ram.py` passes;
  - the stack peaks of `uart_shell` and the supervisor keep their recorded margins.
- [ ] AC12 — `kernel/duneos_kernel/include/duneos/api.h` and the `SYM` rows of `symbols.c` are unchanged. `DUNEOS_ABI_VERSION` is 22 or the value of the base.
- [ ] AC13 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on every board of the CI matrix, `python3 tools/dbt.py buildall` passes, and the pytest floor is not lowered.
- [ ] AC14 — **Board, M5 Core first, headless**, `tests/board/cat-ctrlc-uart.yaml` plus its PC half:
  - the steps of AC8 on the real line;
  - `tests/board/serial_rx_first_transfer.py`, digests equal;
  - three boots with a clean klog;
  - median idle internal free memory not lower by more than 128 B;
  - no `forced after` line in klog for `cat`, `sleep`, `ping` and `tail`.
- [ ] AC15 — **Board, Guition in mode B** (`usbmode jtag`), headless: `ping` without `-c`, `sleep 100` and `cat` each stop on Ctrl-C with status 130. `stop jtag_shell` then `start jtag_shell` from another shell gives a prompt that answers.

### Stage 2
- [ ] AC16 — `test_n_tty.c` adds: a read returns one line; a short read keeps the rest; `VERASE` and `VKILL`, including on an empty line; `VEOF` on an empty line gives 0 once, then input works again; `VEOF` after text gives the text without a newline; the 256th character is dropped and the line can still end; exact echo bytes with and without `ECHO`; an unfinished line becomes readable when `ICANON` is cleared.
- [ ] AC17 — QEMU:
  - `cat`, `hello`, Enter, Ctrl-D: `hello` is printed back and `$?` is 0;
  - `cat > /data/t`, two lines, one corrected with Backspace, Ctrl-D: `sha256sum` equals the expected text;
  - `wc` counts typed input;
  - after each, the prompt's arrows, history, Tab and Ctrl-D (delete under the cursor) work as before.
- [ ] AC18 — A host test captures every byte written during `passwd` on an owned terminal: no character of the password appears, and `ECHO` is back afterwards, also when it is stopped by Ctrl-C. On a telnet socket the behaviour is unchanged.
- [ ] AC19 — After `rb` is killed in the middle of a transfer, the next command has the previous speed, `ISIG` and `ICANON` (QEMU).
- [ ] AC20 — Board: M5 Core, then Guition mode B, with the steps of AC17 and AC19 and the budgets of AC11 and AC14.

### Stage 3
- [ ] AC21 — A host suite of the CDC receive path: Ctrl-C is seen when its 512 B buffer is full, and nothing waits or allocates in the TinyUSB callback.
- [ ] AC22 — Board, headless, CardPuter, then Guition, then T-Embed last: the steps of AC8 and AC17 on `/dev/ttyGS0`, `tests/board/cdc-burst.yaml`, and `reboot download` still answered. `nfc_bridge`'s device is transparent after `stop usb_shell`: 256 byte values come back unchanged.
- [ ] AC23 — A pytest reads the board scripts and refuses a bare `cat`, `wc`, `head`, `grep` or `sed` with no input. It would now wait for a key.

### Every stage
- [ ] AC24 — Documentation, in the same change:
  - a new ADR, 087 (086 is taken on the scheduler branches), with this design and the refused alternatives; addenda to ADR 059, 060, 062, 066 and 083;
  - the deviation block of `termios.h`;
  - `docs/user/shell.md` ("Stop a command", the keys table, end the input with Ctrl-D), `docs/dev/the-sdk.md`, `writing-an-app.md`, `kernel-internals.md`, `docs/qemu-test-bench.md`;
  - the READMEs of `jtag_shell` (its Ctrl-C warning goes), `cat`, `ping`, `tail`, `logread`, `head`, `wc`, `passwd`;
  - `posix_profile.yaml` notes and the regenerated conformance page;
  - `ROADMAP.md`, `project/roadmap/board-runs-pending.md`, `project/port-inventory.md`, `CHANGELOG.md`.

  `mkdocs build --strict` passes, and no ticket name appears in `docs/dev` or `docs/user`.

## Out of scope

- Process groups, `fg`, `bg`, Ctrl-Z, SIGQUIT, SIGTTIN, a stopped state.
- Pseudo-terminals, `telnetd` and `g_shell` beyond stage 1's end-of-file rule.
- The relay of a child's fd 1 and fd 2, and any output processing (`OPOST`, `ONLCR`): the shell keeps writing `\r\n`.
- Moving the JTAG port off ESP-IDF's driver (a HAL-LL-01 stage), and `rx`/`rb` over it.
- The interrupt handler, transmit path and line settings of `hal_uart.c`.
- A program that never makes a system call: the watchdogs stay the only way to end it.
- Programs outside a shell's session that open or read a terminal by themselves.
- bspgen-generated files, `duneos_api_t`, the boards' `board.yaml`.

## Risks

- **The serial shell is the M5 Core's only door.** A fault in the read path leaves no shell. The PC can always reflash that board through its CP2104 bridge. QEMU runs the real shell first, the M5 runs before any other board, and the T-Embed is last. A shell whose claim is refused must still give a prompt.
- **A transfer slowed or corrupted.** The new layer sits between `rb` and the ring. With `ISIG` off it must add no copy limit and change no byte (AC9, AC14).
- **Two tasks taking bytes at once** (the child's read, the owner's wait) could reorder them. Taking and examining must be one step, and its lock must never be held by a task that can be deleted.
- **A shell blocked while writing** (a PC that stopped reading) does not look at the terminal. Ctrl-C then waits for the write to end, as today, unless the child is reading.
- **dbt and list abandonment.** `dbt shell run` types `CMD; echo MARK:$?`. After an interrupt the mark no longer comes. `shell.py` already sends it again when a prompt returns (`run()`, the `resent` branch); the tests must cover it on every shell.
- **Password on the screen.** Stage 2 turns echo on for commands. AC18 is the guard.
- **New waits in existing scripts** once `usb_shell` children read the terminal (AC23).
- **Program memory of the M5:** 264 B spare beside `bala`. A larger `uart_shell` breaks that profile.
- **LEG-37:** the read path gets deeper on every shell and command stack. The end-of-stack watchpoint stays armed, and peaks are read on each board.

## Open questions

- Q1 — On the CardPuter and the T-Embed, typing `cat` or `wc` alone over USB ends at once today, because the command has no keyboard. As on Linux, it would wait for what you type, until Ctrl-D or Ctrl-C. Do you want that?
  Default: yes, in stage 3. It makes the three cable shells behave the same, and Ctrl-C will always get you out.
- Q2 — Typing text into a running command over telnet or in the graphical shell, and Ctrl-C in the graphical shell, need one more kernel piece, a "pseudo-terminal", costing about 300 B of memory per open session. Should it be a separate ticket after this one?
  Default: yes, a separate ticket. Ctrl-C already works in telnet, and the serial shells need none of it.
