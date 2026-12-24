# start

Starts an app or service that you stopped earlier.

## Example

```text
$ stop wifi_daemon
stop: 'wifi_daemon' stopped
$ start wifi_daemon
start: 'wifi_daemon' started
```

A service stopped with [`stop`](../stop/README.md) or [`kill`](../kill/README.md)
stays stopped until you run `start` or reboot the board.

## Usage

```text
start <name>
```

Exactly one name is accepted. Errors exit with status 1:

| Message | Meaning |
| --- | --- |
| `'name' not found or not stopped` | No stopped app has that name. `start` only brings back what was stopped. |
| `'name' is already running` | Nothing to do. If you just stopped it, the stop may not have finished: wait a moment. |
| `'name' out of memory` | There is not enough free RAM to launch it. |

To launch an app that was never running, type its name in the shell, as
described in [Running apps](../../../../docs/user/running-apps.md).
[`services`](../services/README.md) lists what is running and what is stopped.
