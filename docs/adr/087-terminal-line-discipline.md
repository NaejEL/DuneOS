# ADR 087 — The console is a terminal: Ctrl-C is taken by the kernel

Status: Proposed 2026-12-25. Builds on [ADR 059](059-shell-spawn-and-wait.md) (the shell spawns and waits), [ADR 060](060-stop-is-a-request.md) (a stop is a request) and [ADR 066](066-processes-without-fork.md) (children and their ids) and [ADR 062](062-native-vfs.md) (the VFS the console reads through).

## Context

Ctrl-C stopped a command only when the shell happened to read the console between two bounded waits, and only when the command was not reading the console itself. `cat` with no input, `sleep 100`, a pipeline or a loop either ignored the key or lost the bytes behind it. Each program that wanted the key (`ping`, `tail -f`, `logread -f`) read fd 0 and compared a byte with `0x03`, and the shell kept a 260-byte type-ahead buffer of its own.

## Decision

1. **One terminal in the kernel**, about 288 bytes of static data (`duneos_tty_t`: a 256-byte queue and the owner). A shell claims its console with `ioctl(fd, TIOCSCTTY)`; a second claimer gets `EPERM`; the terminal is released when its owner is reaped. With no owner, or with `ISIG` and `ICRNL` off, every byte passes unchanged (`rb`, `rx`, an app that reads `/dev/uart0` itself).
2. **A pure line discipline** (`n_tty.c`, no driver and no RTOS header): `ISIG` with `VINTR`, `NOFLSH`, `ICRNL`. It is tested alone on the host.
3. **Ctrl-C stops the foreground whoever reads.** A foreground child (the owner's running non-background children and what they started) reads fd 0 through the terminal; a job reads `EIO`; a child of another shell reads end of file. The owner's own prompt reads `0x03` as data, because its line editor handles it. A byte is taken from the port and examined in one step under a spinlock that holds no wait and cannot be deleted inside; waits happen outside it, in 100 ms slices, so a stop ends a blocked read within about 150 ms.
4. **The owner's wait learns of the key too.** `duneos_child_wait_err` examines the terminal at least every 100 ms and answers `-EINTR` once after the kernel stopped the foreground (status 130, `SIGINT`). The shell prints `^C` once, and the list, `for`, `while` or script that command was in ends with it. Typed-ahead bytes stay in the queue for the next prompt.
5. **No new exported symbol.** The `SYM` rows and `api.h` do not change (the ABI stays at its value): the fd-0 read, `fcntl`, `ioctl` and `select` are hooked inside their existing bodies. A program that wants the key catches `SIGINT` (`ping` still prints its statistics).
6. **The USB Serial/JTAG console is a terminal too** (`tty_jtag.c`): DuneOS polls the port with a zero wait, never ESP-IDF's blocking VFS read, so a deleted reader leaves nothing taken.

## Consequences

- `uart_shell` and `jtag_shell` do not read the console while a command runs; `usb_shell` and the telnet shell keep their own reading until stage 3.
- A command that reads fd 0 with no input now waits for a key until Ctrl-D (stage 2) or Ctrl-C.
- The terminal's budget is part of the review: 384 bytes of static data at most, no new IRAM symbol.

## Alternatives

- **A process-group model with sessions.** Needs a signal table per task and costs more than the 264 bytes the Core's program pool has to spare. Refused.
- **The shell polls harder.** Cannot reach a program that is itself reading the console.
- **A pseudo-terminal per session** (telnet, graphical shell): about 300 bytes per session; a separate ticket.
