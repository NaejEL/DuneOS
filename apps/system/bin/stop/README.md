# stop

Stops a running app or service and keeps it stopped.

## Example

```text
$ stop wifi_daemon
stop: 'wifi_daemon' stopped
$ services
NAME                STATE   POLICY      RESTARTS
--------------------------------------------------
uart_shell          active  always      0
wifi_daemon         stopped always      0
```

Even a service set to restart by itself does not come back. It stays stopped
until you run [`start`](../start/README.md) or reboot the board.

## Usage

```text
stop <name>
```

Take the name from [`ps`](../ps/README.md) or [`services`](../services/README.md).
Exactly one name is accepted. Errors exit with status 1:

| Message | Meaning |
| --- | --- |
| `'name' not found` | No app has that name. |
| `'name' is this shell` | You cannot stop the shell you are typing in. |
| `'name' is still starting, try again` | The app is not fully up yet. |

[`kill`](../kill/README.md) does the same for several names at once.
To stop an app and launch it again in one step, use [`restart`](../restart/README.md).
