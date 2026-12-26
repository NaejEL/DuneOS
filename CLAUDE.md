# CLAUDE.md

DuneOS is a small OS for ESP32 boards on ESP-IDF 6.1.1. It loads separately built apps (`.dap`, ET_REL ELF)
at run time, exposes POSIX files, threads and sockets, and generates each board's configuration from
`boards/<board>/board.yaml`. There is no MMU.

## Commands

```bash
echo m5stack-cardputer > .duneos_board           # the board, per developer
python tools/dbt.py flash kernel --build-only    # build the kernel (always dbt, never raw idf.py)
python tools/dbt.py system flash                 # system image and embedded apps
python tools/dbt.py test                         # pytest and C host suites; --qemu boots the kernel
python tools/dbt.py shell run "ps"               # one command on a connected board
cd apps/user/hello_world && python ../../../tools/dbt.py build
```

## Where things are

| Path | What |
| --- | --- |
| `kernel/duneos_kernel`, `kernel/duneos_loader`, `kernel/duneos_boot` | kernel, ELF loader, boot |
| `arch/<chip>/hal`, `platform/<sdk>` | the only places that include SDK headers |
| `lib/` | pure C shared by kernel, apps and host tests; `lib/sched` is our scheduler |
| `libdune/`, `sdk/` | what apps link |
| `apps/system`, `apps/user` | services and commands, apps; each has its own `README.md` |
| `tools/dbt/` | the build tool and its tests |
| `tests/host/`, `tests/board/` | C host suites, scripts run on a real board |

How-to: [driver](docs/dev/adding-a-driver.md), [board](docs/dev/adding-a-board.md),
[architecture](docs/dev/adding-an-architecture.md), [app](docs/dev/writing-an-app.md), [tests](docs/testing.md), [before a pull request](CONTRIBUTING.md).
Why: [docs/adr](docs/adr/). What is left: [ROADMAP.md](ROADMAP.md).

## Writing

- **Little prose.** A comment says why, in one line, only when the code cannot. No ticket number, no history, no
  measurement log: git has them.
- Changelog: one short line per change a user sees. Commit message: a few sentences.
- Update a page only when it became wrong. Describe a command, never a particular board or pin.
- No spec for what fits in the conversation. Delete a spec once it is delivered.
- English in the repository. No test that checks wording.

## Rules

- Kernel: C17, `int` 0 or `-errno`, no SDK header outside `arch/` and `platform/`, FreeRTOS only through `osal.h`.
- An exported symbol or an ABI struct that changes bumps `DUNEOS_ABI_VERSION` (`abi.h`).
- Never edit generated files: `board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`.
- Never commit `.duneos_*`, `dependencies.lock` rewritten by another target, or logs.
- What changes a board's image runs on that board before `main`. Text alone needs no new run.
- A structural choice, a new `board.yaml` or manifest field, or a new `dbt` command is the owner's.
- Command, daemon and file names follow Linux, and keep their Linux meaning.

## Traps

Memory
- RAM is the scarce resource. The CardPuter has no PSRAM; look at the largest free block, not the total.
- The main task's stack is nearly full: one more frame or a large local on the boot path corrupts the heap.
- Heap code runs from flash: no `IRAM_ATTR` function and no IRAM interrupt may allocate or free.
- A `malloc` sized from a file's content needs a bound or a log line.
- Task stacks are 16-byte aligned, and a static TCB outlives its task.

Apps
- An app reads its arguments through `/tmp/.exec_args`: its manifest needs FS_READ.
- Read into a stack or static buffer of the app's own slot; other pointers get `EFAULT`.
- `printf` and `vTaskDelay` are not exported. A new pure libc name goes in `tools/dbt/libc_pure.yaml`, not in
  `symbols.c`.
- Wait with `duneos_input_select()`, never a loop on `select() <= 0`: it spins until the watchdog resets.

Kernel
- A driver registers itself with `DUNEOS_DRIVER_REGISTER` and needs a row in `fs_perm.c`, or every app is refused.
- `ESP_ERROR_CHECK` inside ESP-IDF aborts: check first and return an errno.
- Give every wait on hardware a limit, one operation per `liveness_guard` section.
- ESP-IDF's pthread calls crash on a task that is not a pthread: go through the kernel's wrappers.
- Check a safety guard in the built object: behind a `#if CONFIG_*` it may be compiled out.
- `duneos_slot_info_t` exists in `libdune.h` and `supervisor.h`: change both.

Boards
- CardPuter: no UART0 header, never route a console there.
- T-Embed: no reset button without opening it. A TinyUSB profile keeps `usb_shell` and `reboot`, its only way
  back to download mode. SD, screen and radio share one SPI bus.
- USB file transfer is MTP. Read `docs/dev/usb-msc-shared-spi.md` before touching mass storage.

Build and tests
- `arch.cmake` tests `IDF_TARGET_ARCH` too: `CONFIG_*` is empty during ESP-IDF's requirements phase.
- No inline comment in `partitions.csv`.
- Tests read the git index: `git add` before running them. They never open an ignored file and never call
  `tools/dbt.py`; use `dbt.cli.main()`.
- An `app.elf` belongs to the board that built it (`build/app.board`).
