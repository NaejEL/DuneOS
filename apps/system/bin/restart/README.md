# restart

Stops a running app or service and starts it again.

## Example

```text
$ restart wifi_daemon
restart: 'wifi_daemon' queued
```

`queued` means the restart is scheduled. The app goes down, then comes back
a moment later. Check it with [`services`](../services/README.md).

## Usage

```text
restart <name>
```

Take the name from [`ps`](../ps/README.md). Exactly one name is accepted.
Errors exit with status 1:

| Message | Meaning |
| --- | --- |
| `'name' not found` | No app has that name. |
| `'name' is still starting, try again` | The app is not fully up yet. |

To keep a service down, use [`stop`](../stop/README.md); it stays stopped
until [`start`](../start/README.md) or a reboot.
