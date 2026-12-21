# ADR 082 — Pin groups: functions that share a port take its pins when opened and give them back when closed

**Status:** Proposed · 2026-12-21 — accepted once the headless run `tests/board/pinmux-01.yaml` passes on the CardPuter and the LEG-37 cold boots pass on the CardPuter, the T-Embed and the M5Stack Core (`specs/SPEC-pinmux-01-shared-port-functions.md`).

## Context

The CardPuter's Grove port (GPIO1 and GPIO2) is either a UART, for the HLK-LD2450 radar, or an I2C bus, for i2cscope and the `i2c` command. Both drivers took their pins at boot and kept them for ever, so the board declared only the UART and `/dev/i2c-0` did not exist. Both functions should work without reflashing: the app that needs one opens it, and the other is released.

## Decision

1. **A group names the functions of one port.** `board.yaml` gains a top-level `pin_groups: {<name>: {idle_pull: none|up|down}}` and a `pin_group: <name>` on each member, a `uart` entry or the `i2c` id 0 entry. Pins stay declared once, in the section that uses them. bspgen writes the group table and each member's group index into `board_config.h`; a board without groups generates the same files as before.
2. **Pins are taken at open, not at boot.** Every node of a group is registered at boot and none initialises its HAL. The first open of a function initialises its HAL with the baud or frequency from `board.yaml`; further opens, from any process, share it and are counted; the last close deinitialises the HAL and returns each pin of the function to an input with the group's `idle_pull` (the new `duneos_hal_gpio_release`). A UART opened fresh starts with the line settings from `board.yaml`. Boot-time init would hold the pins for the whole run and leave the second function nothing to open.
3. **Another function of a held group fails with `EBUSY`** and one `klog_w` naming the group, the requested node and the holder. Nothing switches automatically: the kernel never closes a holder to satisfy another open. Killing an app closes its fds, so a kill gives the port back.
4. **The HAL is never deinitialised under a call.** `drv_uart` and `drv_i2c` bracket every call into the hardware; a close that arrives during a call defers the deinitialisation to the call's end. `I2C_RESET` on a held function reinitialises it and keeps the hold. The group records the task inside each call (at most three at once; a fourth call waits for a slot). A call ends when it returns or when the supervisor reaps its task (`pinmux_task_reap()`, called right after the task is deleted), never on a timeout: a long call, such as a UART drain or an I2C transfer waiting on a stuck slave, keeps the HAL up for as long as it runs. A function that opens the group after the holder closed waits up to a second for those calls, then is refused with `-EBUSY`. A task reaped inside `hw_init` or a release returns the group to idle, and a release that was waiting on its calls runs at the reap. A `leave` from a function that no longer holds the group is ignored. A concurrent open of the function being initialised waits for that init and shares it; a refusal during another function's init names that function. A holder released while a `/dev/logic0` observer is still on the group leaves the pins to the observer, whose last exit returns them to the idle pull.
5. **`/dev/logic0` is an observer.** When `LOGIC_SET_CONFIG` names a pin of a group, logic0 holds that group as an observer until its fd closes. An observer is compatible with an I2C function, whichever came first, and exclusive with a UART function, both ways. The electrical reason: logic0 makes each channel an input with a pull-up, which matches the idle state of an open-drain line (the point of i2cscope's bus sniffer) but would cut a push-pull TX.
6. **bspgen refuses what cannot work:** an undeclared group, a group with fewer than two members, a group pin another section claims, two `uart`/`i2c` sections on the same pin without a shared group, `pin_group` on any other section, on a console UART or on an I2C bus a kernel consumer uses (`audio.codec.i2c_id`, `gpio_expanders`), and an `idle_pull` outside `none|up|down`. The T-Embed's and the M5 Core's deliberate pin sharing between `spi` and `display` or `lora` is outside the check.
7. **A resident service holding a function holds the group for its whole life.** An `init.yaml` entry that opens `/dev/uart1` or `/dev/i2c-0` blocks the other function until it stops. This is documented in `docs/dev/adding-a-board.md`, not prevented.
8. **No ABI change.** Node names, permissions and the export table are untouched; `DUNEOS_ABI_VERSION` does not move. Apps that depend on the port report it themselves with the node path and the errno: radar shows `/dev/uart1 busy` and retries about once a second, i2cscope tells a busy port from a board with no bus.

## Consequences

- The arbitration (`drivers/pinmux.c`) is a pure unit over the HAL, compiled by `tests/host/test_pinmux.c`. It creates no task, queue, timer or semaphore and allocates nothing: a critical section guards a few bytes per group. The HALs it calls allocate on open and free on close.
- UART1's driver no longer installs at boot on the CardPuter, which returns its RX buffer to the heap at idle.
- A UART's line settings no longer outlive the last close on a grouped port.
- A refused open costs one log line; an app that retries (radar, once a second) writes one per attempt.

## Alternatives considered

- **Two board variants.** Reflashing to switch is what the owner wanted to avoid.
- **A single multiplexed node.** It changes the node names every app and permission row depends on.
- **Closing the holder to satisfy a new open.** It would kill a running app on another app's behalf; the refusal is the honest answer.
- **Observers allowed beside a UART.** The pull-up would corrupt the line the radar drives.
