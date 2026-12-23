# services

Lists the background services and whether each one is running or stopped.

## Example

```text
$ services
NAME                STATE   POLICY      RESTARTS
--------------------------------------------------
uart_shell          active  always      0
wifi_daemon         stopped always      0
battery_daemon      active  always      1
```

`wifi_daemon` was stopped with [`stop`](../stop/README.md). A service you stop
stays stopped until you run [`start`](../start/README.md) or reboot the board,
even if its policy says `always`.

## Usage

```text
services
```

No options or arguments. When nothing is running it prints `(no running services)`.
It lists at most 16 entries.

| Column | Meaning |
| --- | --- |
| `STATE` | `active` if it is running, `stopped` if not. |
| `POLICY` | What happens when it exits: `always` restarts it, `on-failure` restarts it only after an error, `no` leaves it down. |
| `RESTARTS` | How many times the system has restarted it. |

To change a service, use [`stop`](../stop/README.md), [`start`](../start/README.md)
or [`restart`](../restart/README.md). For memory use, see [`ps`](../ps/README.md).
