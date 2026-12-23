# kill

Stops one or more running apps by name.

## Example

```text
$ ps
NAME             DATA   STACK use/rsv     HEAP use/rsv
uart_shell       2048     1812/8192          312/4096
battery_daemon    512      900/4096          120/2048
$ kill battery_daemon
kill: 'battery_daemon' stopped (start battery_daemon relaunches it)
```

Use the name that [`ps`](../ps/README.md) shows.

## Usage

```text
kill <name>...
```

* You can give several names. Each one is reported on its own line.
* There are no signals. `kill -9 name` is refused with `kill: signals are not supported`.
* A service that restarts by itself stays down once you kill it. It comes back
  when you run [`start`](../start/README.md) or when the board reboots.
  [`stop`](../stop/README.md) does the same thing.
* The app is asked to stop and given a moment to reach a safe point. If you
  run `start` right after, you can get `'name' is already running`. Wait
  a second and try again.
* `kill` exits with status 1 if any name could not be stopped.

| Message | Meaning |
| --- | --- |
| `no running app 'name' (see ps)` | No app has that name. |
| `'name' is this shell` | You cannot kill the shell you are typing in. |
| `'name' is still starting, try again` | The app is not fully up yet. |
