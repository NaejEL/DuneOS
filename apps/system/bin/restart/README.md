# restart

Stops a running service and starts it again, for example after you changed its configuration.

## Example

```text
$ edit /data/syslogd/syslog.conf
$ restart syslogd
restart: 'syslogd' queued
```

`queued` means the restart is on its way. The service goes down, then comes back a moment later. Check it
with [`services`](../services/README.md).

## Usage

```text
restart NAME
```

It works on what the board started by itself. A program you started from the shell, with `&`, is refused
with `failed (-16)`: stop it with [`killall`](../killall/README.md) and type its command again.

Exactly one name is accepted. Errors end with status 1:

| Message | Meaning |
| --- | --- |
| `'NAME' not found` | Nothing with this name is running |
| `'NAME' is still starting, try again` | It is not fully up yet |

To keep a service down, use [`stop`](../stop/README.md).
