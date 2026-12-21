Status: DELIVERED
Blocking questions: none
Priority: 3
Depends on: none.
Delivered when: the verifier approves AC1-AC17; then, before merge, the orchestrator's headless board runs AC18-AC21 pass on the CardPuter (USB 3-2), and LEG-37 (AC22) passes on the CardPuter, the T-Embed (USB 3-4) and the M5Stack Core (`/dev/ttyUSB0`), since the change alters what those boards link (CLAUDE.md, LEG-37). The owner's visual check of i2cscope (AC21 point 3) joins the next batched human session and does not gate the merge.
Files scope: specs/SPEC-pinmux-01-shared-port-functions.md, tools/duneos-bspgen.py, tools/dbt/board_facts.py, tools/dbt/boardgen.py, tools/dbt/tests/**, boards/m5stack-cardputer/board.yaml, kernel/duneos_kernel/src/drivers/drv_uart.c, kernel/duneos_kernel/src/drivers/drv_i2c.c, kernel/duneos_kernel/src/drivers/i2c_bus.c, kernel/duneos_kernel/src/drivers/i2c_bus.h, kernel/duneos_kernel/src/drivers/logic/**, kernel/duneos_kernel/src/drivers/pinmux.c, kernel/duneos_kernel/src/drivers/pinmux.h, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/hal_gpio.h, kernel/duneos_kernel/sources.cmake, kernel/duneos_kernel/CMakeLists.txt, arch/xtensa_esp32s3/hal/hal_gpio.c, arch/xtensa_esp32s3/hal/hal_uart.c, arch/xtensa_esp32s3/hal/hal_i2c.c, apps/user/i2cscope/i2cscope.c, apps/user/radar/**, apps/user/test_pinmux/**, tests/host/**, tests/board/pinmux-01.yaml, docs/dev/**, docs/adr/082-pin-groups.md, docs/adr/README.md, mkdocs.yml, CHANGELOG.md, ROADMAP.md, project/roadmap/**, project/port-inventory.md, .github/workflows/ci.yml, .knowledge/**
Verified: factory-run-20261221-024756
Scope limits:
- `apps/user/i2cscope/i2cscope.c` changes only the text of its open-failure message (Q3).
- `apps/user/radar/**` changes only for Amendment A; `sdk/**` is not touched.
- `boards/m5stack-cardputer/board.yaml` changes only the Grove port's UART1/I2C0 sections, their comments and the new group.
- `hal_uart.c` and `hal_i2c.c` change only so that a release leaves the pins detached.
- `supervisor.c` changes only to call `pinmux_task_reap()` right after each `osal_task_delete` of an app task or app thread (the reap path at `osal_task_delete(msg.task)` ~line 1213 and in `threads_reap()` ~line 2315).

Not in scope: every bspgen-generated file (`board_config.h`, `sdkconfig.board`, `partitions.csv`, `idf_target.txt`), `dependencies.lock`, `kernel/duneos_kernel/include/duneos/abi.h`, `libdune/**`, `third_party/**`, `sdkconfig.defaults`, every existing profile under `profiles/**`, every `boards/*/board.yaml` other than the CardPuter's, `kernel/duneos_kernel/src/fs_perm.c`.

# SPEC — PINMUX-01: functions that share a port take its pins when opened and give them back when closed

## Context

- **Owner request, 2026-12-20.**
  - On the CardPuter the Grove port (GPIO1/GPIO2) is either a UART or an I2C bus, so with the radar app i2cscope cannot work.
  - Both should work without reflashing: launching an app closes the function it does not need and opens the one it needs.
- **What `boards/m5stack-cardputer/board.yaml` declares today.**
  - `uart: - id: 1` with `tx_pin: 2`, `rx_pin: 1`, `default_baud: 256000`. This is the HLK-LD2450 radar link, a PO decision of 2026-08-09 (`specs/SPEC-radar-ld2450.md`).
  - The `i2c: - id: 0` block (`sda_pin: 2`, `scl_pin: 1`, `freq_hz: 400000`) is commented out, so `/dev/i2c-0` does not exist. i2cscope (`apps/user/i2cscope/i2cscope.c:220-236`) shows "no /dev/i2c-0 on this board / Grove port is radar UART".
  - `logic:` is a bare key. It enables `/dev/logic0` and names no pins.
- **bspgen.**
  - `tools/duneos-bspgen.py` refuses a doubly-claimed pin only within a section's own check, each using `_declared_pins()` (`:341`): audio `:480-500`, wifi `:558-568`, `hold_low_pins` `:831-836`, leds `:1090-1096`.
  - Nothing compares `uart` against `i2c`. Both blocks on the same pins would generate cleanly, and both drivers would take the pins at boot.
  - Two boards share pins between sections on purpose:
    - the T-Embed: GPIO9 and GPIO11 (`spi[0]` + `display`), and GPIO15 (`pwr_enable_pin` + `lora`);
    - the M5 Core: GPIO23 and GPIO18 (`spi[0]` + `display`).
    
    A new general check must leave them alone.
  - `validate()` (`:1139-1147`) requires I2C bus id 0: the kernel I2C stack is single-bus.
- **Drivers take their pins at boot, forever.**
  - `drv_uart.c`: `uart1_init` runs from the driver's `init` at registration. `uart_dev_t.tio` keeps the line settings "until reboot".
  - `drv_i2c.c:73-77`: `drv_i2c_register` calls `i2c_bus_init()` at boot. `I2C_RESET` (`drv_i2c.c:30`) is `i2c_bus_reinit()`, a deinit followed by an init.
  - `i2c_bus.c` keeps one `s_bus`. `i2c_transfer` reads it without a lock and returns `ENODEV` when it is NULL.
  - Kernel-internal callers of `i2c_transfer`: `audio/codec_es8311.c`, `gpio/drv_gpiochip_pcf8574.c`, `gpio/drv_gpiochip_sx1509.c`.
  - `dev_driver.h`: an `init` failure keeps the node out of `/dev`. `devfs_open`/`devfs_close` (`vfs_dev.c:103-137`) call the driver's `open`/`close`. `duneos_dev_driver_t` is kernel-internal: it is in neither `symbols.c` nor `abi.h`.
- **HALs.**
  - `hal_uart.h` and `hal_i2c.h` already have `_init`/`_deinit`.
  - The `hal_i2c.c:75-83` deinit removes the devices, calls `i2c_del_master_bus`, and frees the mutex and the handle.
  - The `hal_uart.c:75-80` deinit only calls `uart_driver_delete`: the GPIO-matrix routing is not detached, so TX stays wired to the UART.
  - `hal_gpio.h` has `set_dir`, `set_pull`, `get_level`, `set_level` and `set_intr`, but no call that releases a pin.
  - `hal_uart_read` waits at most 100 ms (`hal_uart.c:82-91`).
  - `arch/riscv32` compiles the portable `hal_gpio.c` of `xtensa_esp32s3` (`arch/riscv32/arch.cmake:25`, ADR 072).
- **`/dev/logic0`** (`drivers/logic/drv_logic.c`, ADR 020).
  - `LOGIC_SET_CONFIG` takes arbitrary channel GPIOs from the app and sets each to input with pull-up. The config is global to the driver, and there is no `close` callback.
  - i2cscope's sniff (`sniff.c:67-97`) opens `/dev/logic0` while it keeps `/dev/i2c-0` open, and on BACK calls `I2C_RESET` to restore the pin routing (`sniff.c:275-277`).
- **Apps and reaping.**
  - i2cscope opens `/dev/i2c-0` at start and closes it at exit (`i2cscope.c:220`, `:260`).
  - radar opens `/dev/uart1` through `ld2450_open` (`radar.c:706`), reads in a pthread, and falls back to demo mode on any open failure (`:717-720`).
  - The supervisor closes every fd a dead or killed app left open before unloading it (`supervisor.c:1335-1345`).
  - `dup` shares one open file, and the backend closes on the last reference (`vfs_fdtable.c:84-135`).
- **Permissions.** `fs_perm.c` `dev_node_perm()` maps `i2c-*` to I2C and `uart*` to UART, and `logic0` is exempt (ADR 047, Q4). No node name changes, so no row changes.
- **Other boards.**
  - Port A on the M5Stack Core (`i2c` 21/22) and the T-Embed's Qwiic (`i2c` 8/18) share their bus with on-board chips: the MPU9250 and IP5306 on the Core, the BQ25896, BQ27220 and PN532 on the T-Embed.
  - Port C on the M5 Core is not declared.
  - The CardPuter is the only board that needs a group today.
- **Constraints.**
  - RAM is the owner's first priority, and the CardPuter has no PSRAM.
  - ESP-IDF only under `arch/` (`dbt port-inventory --check`).
  - `DUNEOS_ABI_VERSION` changes only on a breaking ABI change.

## Scope

1. **Pin groups in `board.yaml`** (bspgen, boardgen, board_facts).
   - A new top-level key `pin_groups:` maps a group name to its properties. The first property is `idle_pull: none|up|down` (default `none`): the state a released pin returns to, always as an input.
   - A `uart:` entry or the `i2c:` id 0 entry joins a group with `pin_group: <name>`.
   - bspgen accepts a pin claimed by two `uart`/`i2c` sections only when both name the same group. A bare double claim between `uart`/`i2c` sections is refused (a new check).
   - bspgen also refuses:
     - a group that is not declared;
     - a declared group with fewer than two members;
     - a group pin also claimed by a section outside the group (through `_declared_pins`);
     - `pin_group` on a section other than `uart`/`i2c`;
     - `pin_group` on a UART the kernel uses as its console;
     - `pin_group` on an I2C bus that a kernel consumer uses (`audio.codec.i2c_id`, `gpio_expanders` on I2C).
   - The generated `board_config.h` describes each group and its members, so the kernel can build a constant table.
2. **Arbitration in the kernel (`drivers/pinmux.c`).**
   - A pure unit that reaches the hardware only through the HAL (function pointers or a HAL header), so the host suite compiles the same source.
   - Every node of every group is registered at boot. None takes its pins or initialises its HAL at boot.
   - The first open of a function routes the pins: it initialises that function's HAL with the baud or frequency from `board.yaml`. Further opens of the same function, from any process, share it and are counted.
   - An open of another function of a held group fails with `-EBUSY` (the app sees `-1`/`EBUSY`) and writes one `klog_w` naming the group, the requested node and the holding node.
   - The last close deinitialises the HAL and returns every pin of the releasing function to an input with the group's `idle_pull`.
   - A function in no group keeps today's behaviour: initialised at boot, never released.
   - The HAL is never deinitialised while a call into it on that function is in progress.
   - `I2C_RESET` on a held I2C function reinitialises it and keeps the hold.
   - A UART function opened fresh starts with the line settings from `board.yaml`.
3. **`/dev/logic0` as an observer.**
   - When `LOGIC_SET_CONFIG` names a pin of a group, logic0 holds that group as an observer until its fd closes. This gives logic0 a `close` callback.
   - An observer is compatible with an I2C function of the group, whichever came first.
   - An observer is exclusive with a UART function both ways: each side gets `-EBUSY` with one `klog_w` naming the holder.
   - A pin in no group behaves as today.
4. **HAL.**
   - One new call in `hal_gpio.h` detaches a pin from every peripheral and leaves it an input with a given pull. It is implemented in `arch/xtensa_esp32s3/hal/hal_gpio.c` and used on release.
   - `hal_uart.c` and `hal_i2c.c` change only as far as a release needs.
5. **The CardPuter.**
   - `board.yaml` declares a `grove` group holding `uart` id 1 (unchanged values) and `i2c` id 0 (`sda_pin: 2`, `scl_pin: 1`, `freq_hz: 400000`). Its comments are rewritten to describe the shared port.
   - i2cscope's open-failure text tells "no I2C bus" (`ENOENT`) apart from "port in use by another function" (`EBUSY`) (Q3).
6. **Test bin `apps/user/test_pinmux`**, headless, `permissions: 42` (UART|I2C|FS_READ):
   - `hold <node> <seconds>`: opens the node and keeps it;
   - `open <node>`: prints `ok` or the errno name, then closes;
   - `logic <gpio> <gpio>`: opens logic0 and calls `LOGIC_SET_CONFIG`, then prints `ok` or the errno name;
   - `cycle <n>`: alternates opening and closing `/dev/uart1` and `/dev/i2c-0` n times, then prints the failure count and the free heap before and after.
7. **Docs and tracking.**
   - `docs/dev/adding-a-board.md`: the group syntax, the rules and the daemon caveat.
   - `docs/dev/sdk/sensors-battery.md`: the radar paragraph, saying that demo mode now also means the port is busy.
   - ADR 082 and `docs/adr/README.md`.
   - `CHANGELOG.md`, `ROADMAP.md`, and a row in `project/roadmap/board-runs-pending.md`.
   - `project/port-inventory.md` if the scan asks for it.

## Acceptance criteria

- [ ] AC1 — **bspgen accepts a group.** `tools/dbt/tests/test_bspgen_pin_groups.py` runs bspgen into `tmp_path` on a board with `pin_groups: {grove: {idle_pull: none}}`, and `uart` id 1 and `i2c` id 0 on the same two pins, both `pin_group: grove`. It asserts:
  - bspgen exits 0;
  - the generated `board_config.h` defines `DUNEOS_UART1_TX_PIN`, `DUNEOS_I2C0_SDA_PIN` and a group description naming both members;
  - `sdkconfig.board` has `CONFIG_DUNEOS_DRV_I2C=y`.
  
  Nothing is read from a gitignored path (root `conftest.py`).
- [ ] AC2 — **bspgen refuses each invalid case** with a message naming the pin and the sections, one case each in the same file:
  - the same pins for `uart` and `i2c` with no `pin_group`;
  - `pin_group` naming an undeclared group;
  - a group with one member;
  - a group pin also claimed by a section outside the group;
  - `pin_group` on a section other than `uart`/`i2c`;
  - `pin_group` on a console UART;
  - `pin_group` on the I2C bus that `audio.codec` or a `gpio_expanders` entry uses;
  - an `idle_pull` outside `none|up|down`.
- [ ] AC3 — **No existing board changes behaviour** (a test in `tools/dbt/tests/`):
  - bspgen succeeds on every `boards/*/board.yaml`;
  - for every board but the CardPuter, the regenerated `board_config.h` and `sdkconfig.board` are byte-identical to the merge base's, both regenerated into `tmp_path`;
  - the T-Embed's GPIO9/11/15 and the M5 Core's GPIO18/23 are not refused.
- [ ] AC4 — **The CardPuter declares the group.**
  - `boards/m5stack-cardputer/board.yaml` has `pin_groups.grove`.
  - `uart` id 1 keeps tx 2, rx 1, 256000 and has `pin_group: grove`.
  - `i2c` id 0 has sda 2, scl 1, 400000 and `pin_group: grove`.
  - No comment says the I2C bus is disabled or the port is reserved for the radar.
  - `python3 tools/dbt.py build` of `apps/user/i2cscope` and `apps/user/radar` for the CardPuter succeeds.
  - boardgen and board_facts accept the key, proved by a case in `tools/dbt/tests/`.
- [ ] AC5 — **Host unit for the arbitration.** `tests/host/test_pinmux.c` compiles `kernel/duneos_kernel/src/drivers/pinmux.c` against a fake HAL, is listed in `tests/host/Makefile` `TESTS`, and `make -C tests/host test` passes. It covers:
  - no HAL init before the first open; the first open inits once;
  - a second open of the same function from a second owner does not init again; closing one of the two leaves the HAL up;
  - the last close deinits once and releases every pin of that function with the group's `idle_pull`;
  - an open of the other function while the group is held returns `-EBUSY`, emits exactly one log line naming the group and both nodes, and changes no state; after the release the other function opens;
  - closing every fd of a killed owner releases the group;
  - a failed HAL init leaves the group free and returns its error;
  - `I2C_RESET` while held keeps the hold and the count;
  - a release requested while a fake HAL call is in progress deinits only after that call returns (the fake asserts it is never deinitialised during a call);
  - the logic observer is accepted beside I2C in either order, gets `-EBUSY` beside UART, and makes a UART open get `-EBUSY`;
  - the observer's close releases the group when it was the only holder.
- [ ] AC6 — **A function outside any group is initialised at boot as before.** On a board with no `pin_groups`, `uart1_init` and `i2c_bus_init` still run when the driver registers. Proved by a host case or a `tools/dbt/tests/` case on the generated macros and the driver source.
- [ ] AC7 — **No app-visible ABI change.**
  - `git diff <merge-base> -- kernel/duneos_kernel/include/duneos/abi.h libdune/ kernel/duneos_kernel/src/symbols.c kernel/duneos_kernel/src/fs_perm.c` is empty.
  - `DUNEOS_ABI_VERSION` is unchanged.
  - `tools/dbt/tests/test_devfs_rows.py` passes.
- [ ] AC8 — **The HAL boundary holds.**
  - No file under `kernel/` includes an ESP-IDF or FreeRTOS header it did not include on the merge base.
  - The new GPIO release call is declared in `kernel/duneos_kernel/include/duneos/hal_gpio.h` and implemented in `arch/xtensa_esp32s3/hal/hal_gpio.c`.
  - `python3 tools/dbt.py port-inventory --check` passes.
- [ ] AC9 — **RAM.**
  - The arbitration creates no task, queue, timer or semaphore of its own and does no heap allocation. The HALs it calls allocate what they already allocate, and free it on release.
  - Its static state is at most 32 B per group.
  - On the CardPuter the kernel ELF's `.data` + `.bss` (`xtensa-esp32s3-elf-size`) grows by at most 64 B against the merge base. The figure is recorded in the PR description.
- [ ] AC10 — **i2cscope's message** (Q3).
  - On an open that fails with `EBUSY` the screen says the port is in use by another function.
  - With `ENOENT` it says the board has no I2C bus.
  - It no longer names the radar. Nothing else in `apps/user/i2cscope/` changes.
- [ ] AC11 — **`test_pinmux` builds.**
  - `python3 tools/dbt.py build` in `apps/user/test_pinmux` succeeds for the CardPuter, symcheck included.
  - The manifest has `permissions: 42`, and `tools/dbt/tests/test_bin_args_need_fs_read.py` passes.
- [ ] AC12 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` succeeds with no new warning for `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `m5stack-core` and `guition-jc4880p443c`.
  - `python3 tools/dbt.py buildall` succeeds.
- [ ] AC13 — **Gates.**
  - `python3 tools/dbt.py test` is green.
  - The pytest floor in `.github/workflows/ci.yml` rises by exactly the number of new pytest cases, with a comment line in the file's style.
- [ ] AC14 — **ADR.** `docs/adr/082-pin-groups.md` (Status `Proposed`) records:
  - the group model;
  - why the pins are taken at open rather than at boot;
  - the observer rule for logic0, with its electrical reason: an input with pull-up matches an idle open-drain line but would cut a push-pull TX;
  - the refused cases;
  - that a resident service holding a function keeps the group for its whole life;
  - the absence of an ABI bump.
  
  `docs/adr/README.md` lists it.
- [ ] AC15 — **Board-author docs.**
  - `docs/dev/adding-a-board.md` documents `pin_groups`, `pin_group`, `idle_pull`, the refusal rules, and that an `init.yaml` service opening a group function holds the group for its whole life.
  - `docs/dev/sdk/sensors-battery.md` says the radar falls back to demo mode when `/dev/uart1` is absent or held.
  - `tools/dbt/tests/test_wiki_is_product_docs.py` passes: no ticket ID or phase in `docs/` pages.
- [ ] AC16 — **Tracking.**
  - `CHANGELOG.md` `[Unreleased]` has an entry.
  - `ROADMAP.md` names the work.
  - `project/roadmap/board-runs-pending.md` has a PINMUX-01 row listing AC18-AC22 with their exact commands.
- [ ] AC17 — **The board script exists.** `tests/board/pinmux-01.yaml` holds the steps of AC18-AC21 and parses (a pytest case loads it).
- [ ] AC18 — **Board (CardPuter, `cardputer-full`, `test_pinmux` deployed to `/sd/apps`): basic switch.**
  - `i2c scan` with nothing holding the port: status 0 and no `cannot open`. It lists no device, or the device plugged into Grove.
  - `run -b test_pinmux hold /dev/uart1 120`, then `test_pinmux open /dev/i2c-0`, prints `EBUSY`.
  - `i2c scan` then prints `cannot open /dev/i2c-0: Device or resource busy`.
  - `klog` holds exactly one line per refused open, naming `grove`, `i2c-0` and `uart1`.
  - `kill test_pinmux`, then `i2c scan`: status 0 and scan output.
- [ ] AC19 — **Board: apps and reaping.**
  - `run -b radar`, then `test_pinmux open /dev/i2c-0`, prints `EBUSY`. The radar holds `/dev/uart1` and is not in demo mode.
  - `kill radar`, then `test_pinmux open /dev/i2c-0`, prints `ok`.
  - `run -b i2cscope`, then `test_pinmux open /dev/uart1`, prints `EBUSY`.
  - `kill i2cscope`, then `test_pinmux open /dev/uart1`, prints `ok`.
- [ ] AC20 — **Board: observer and leak.**
  - `test_pinmux logic 1 2` prints `ok` while `test_pinmux hold /dev/i2c-0` runs in the background, and `EBUSY` while `test_pinmux hold /dev/uart1` does.
  - `test_pinmux cycle 50` reports 0 failures and a free-heap difference of at most 256 B.
  - `free` before and after the 50 cycles differs by at most 256 B.
  - `klog` has no `alloc failed` and no alert.
- [ ] AC21 — **Board: idle RAM and the owner's view.**
  - Free heap at idle after boot on `cardputer-full` is recorded in the spec's board-run note. It is not lower than the merge base's by more than 64 B; a gain is expected, since UART1 is no longer installed at boot.
  - Point 3, owner-only and batched: i2cscope scans the Grove port on screen with the radar unplugged, after the radar app has run and exited.
- [ ] AC22 — **LEG-37.**
  - Three cold boots each of the CardPuter, the T-Embed and the M5Stack Core: no stack-overflow or end-of-stack watchpoint report, no watchdog reboot, and the shell is reached.
  - On the T-Embed and the Core, whose I2C is not grouped, `i2c scan` still lists the on-board chips.

**Builder rules.**
- `git add`/commit before running any index-reading test; never `--amend`.
- Never bring back a file version with `git checkout <rev> -- <path>` or `git restore`: the harness ends the run on it.
- Never stage `dependencies.lock`.
- Scratch worktrees go only under `/home/naej/repos/DuneOS.harness-wt/_tmp/wt/`.
- The wiki stays product docs: no ticket IDs or phases in `docs/`.

## Out of scope
- Bspgen-generated files: regenerate them, never edit them.
- `abi.h`, `libdune/`, `symbols.c`, `fs_perm.c`, `sdk/`.
- Every profile, and every `board.yaml` other than the CardPuter's.
- Grouping SPI, display, audio, IR, LED or any section other than `uart`/`i2c`.
- A second I2C bus.
- An automatic switch while a function is held, such as closing a holder to satisfy another open.
- Showing the holder in Settings or `ls /dev` (Q4).

## Risks
- **Use after deinit.** `i2c_transfer` reads `s_bus` without a lock, and the radar reads `/dev/uart1` from a pthread while its main task can close the fd. A release that frees the HAL under a running call corrupts the heap, which is the reason for the in-progress guard (Scope 2, AC5). Reaping after a kill happens once the app's tasks are gone; an in-process close does not wait for that.
- **Pins left routed.** `uart_driver_delete` does not detach the pins. Without the release call, TX keeps driving GPIO2 and an I2C slave on the port sees a stuck line.
- **LEG-37.** Moving the HAL init from boot to open changes the depth and timing of the open path, and `drv_uart` and `drv_i2c` are linked on every board. AC22 runs before merge.
- **klog spam.** An app that retries an open in a loop writes one line per attempt. The in-tree apps open once.
- **A resident holder.** An `init.yaml` service that opens `/dev/uart1` or `/dev/i2c-0` blocks the other function until it stops. This is documented, not prevented.
- **termios state.** Settings on `/dev/uart1` used to last until reboot. On a grouped UART they now reset at each fresh open. The radar sets its own line (`libld2450.c:116-133`), so it is not affected.
- **Static RAM.** It stays bounded (AC9), and the HAL allocations made on open are returned on close (AC20).

## Open questions (defaults taken)
- Q1 — Key names: `pin_groups: {<name>: {idle_pull: …}}` at the top level, plus `pin_group: <name>` on each member section. Pins stay declared once, in the section that uses them, so `_declared_pins` keeps working.
- Q2 — logic0 is an observer allowed beside I2C only. An input with pull-up is electrically the idle state of an open-drain line, which is the point of i2cscope's sniff, but it would cut a push-pull UART TX.
- Q3 — i2cscope: change only the error text (AC10). Opening the same node is the API, and it does not change.
- Q4 — Showing the holder: nothing beyond the `klog_w` on contention, at no RAM or ABI cost.
- Q5 — UART line on a fresh open: the `board.yaml` defaults. A released port has no previous user to inherit settings from.
- Q6 — `idle_pull` defaults to `none`: it never drives a line or loads an unknown device. A board that wants I2C-friendly idle lines says `up`.

**Amendment A (orchestrator, owner remark 2026-12-20: "odd that radar needs no change").**
- Radar's open/close already fits the model: it opens `/dev/uart1` at start (`radar.c:706`) and closes it at exit (`:664`), and reaping covers a kill. Its fallback is the problem: any failed open drops into DEMO mode and shows fake targets, so a busy port looks like a working radar.
- Change radar so that:
  - an `EBUSY` open shows a busy status, not DEMO. The text names only what the app knows on every board: the node it opened (`RADAR_DEV`) and the errno, for example "/dev/uart1 busy". No board-specific name: no "Grove", no port label, no other app's name;
  - it retries the open about once a second, so it switches to live data as soon as the holder exits;
  - DEMO stays only for the owner's `d` toggle, and for `ENOENT` (no UART on the board).
- Keep the change small: no new thread, no RAM growth beyond a few bytes, and the decode path unchanged.
- AC19 adds two checks:
  - with `test_pinmux hold /dev/i2c-0 20` in the background, `run -b radar` gives a radar that is not in demo mode and reports busy, which the board script reads from radar's stdout or klog line;
  - once the hold ends, radar opens `/dev/uart1` within 2 s, which `test_pinmux open /dev/uart1` then answers `EBUSY`.
- `docs/dev/sdk/sensors-battery.md` says this.
- **No board-specific words in an app (both apps).** Neither radar's nor i2cscope's new text names a connector, a board or another app: the same binary runs on any board, DevKitC included. The only names an app may print are the node path and the errno. The kernel's `klog_w` line may name the group from `board.yaml`, because the board declares that name.

**Amendment B (orchestrator, 2026-12-21).**
- The arbitration learns that a task died from the supervisor's reap path: `pinmux_task_reap()` is called right after each `osal_task_delete` of an app task or app thread (`supervisor.c`, scope limit above).
- A call is counted ended only when it returns or its task is reaped, never by a timeout. The HAL is never deinitialised under a live call, however long it runs.
- A task reaped inside `hw_init` or a release returns the group to idle.
- Amendment A's probe is corrected: the board run checks that the radar took the port by opening a function that conflicts with uart1 (`/dev/i2c-0`, or `/dev/logic0` on pins 1 2) and seeing `EBUSY`, not by reopening `/dev/uart1`, which is the same function and is shared.

**Board-run note (2026-12-21, main `4a1f76de`, headless).**
- AC18-AC20: `tests/board/pinmux-01.yaml` 50/50 on the CardPuter (`cardputer-full`, USB 3-2), after three script errors were fixed: `test_pinmux` must also be in `/sd/bin` for the bare command, the `i2c` bin exits 0 after `cannot open`, and i2cscope (18956 B of code) needs the launcher stopped to fit in the exec pool. Handoff 622 ms; `cycle 50` 0 failures, free 124140 B before and after; `free` 129120 B before and after.
- AC21: idle free 10 s after boot 132764 / 132772 / 132768 B, against 132208 / 132212 / 132220 B on the merge base `764f9054` (same board, same profile): about 556 B gained. Point 3 (owner) is open.
- AC22: 3 boots each, shell reached, 0 alerts. Boot stack peak of 5632 B: CardPuter 4436-4516, T-Embed 4520-4536, Core 4308-4372. `i2c scan`: T-Embed 0x55 and 0x6B, Core 0x56, 0x68 and 0x75.
