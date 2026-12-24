# stop

Stops a service or an app by its name, and keeps it stopped.

## Example

```text
$ stop syslogd
stop: 'syslogd' stopped
$ start syslogd
start: 'syslogd' started
```

## Usage

```text
stop NAME
```

Take the name from [`services`](../services/README.md). A service that restarts by itself stays down
after a `stop`, until you [`start`](../start/README.md) it or the board restarts. This is the difference
with [`killall`](../killall/README.md), after which it comes back.

Exactly one name is accepted. Errors end with status 1:

| Message | Meaning |
| --- | --- |
| `'NAME' not found` | Nothing with this name is running |
| `'NAME' is this shell` | You cannot stop the shell you are typing in |
| `'NAME' is still starting, try again` | It is not fully up yet |
