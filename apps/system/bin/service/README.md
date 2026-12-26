# service

Starts, stops and lists the services of the board.

## Example

```text
$ service syslogd stop
syslogd stopped
$ service syslogd status
syslogd is stopped
$ service syslogd start
syslogd started
$ service --status-all
 [ + ]  usb_shell
 [ + ]  syslogd
 [ - ]  splash
```

`[ + ]` is running, `[ - ]` is not.

## Usage

```text
service NAME start|stop|restart|status
service --status-all
```

| Action | What it does |
| --- | --- |
| `start` | Starts a service that is stopped, or one listed in [`init.yaml`](../../../../docs/dev/dbt/system-images.md) that has not run or has ended |
| `stop` | Stops it, waits until it is gone, and keeps it stopped until you `start` it or the board restarts. With [`killall`](../killall/README.md), a service that restarts by itself comes back |
| `restart` | Stops it and starts it again, for example after you changed its configuration. It returns before the service is back |
| `status` | Says if it runs, what the system does when it ends (`always` starts it again, `on-failure` only after an error, `no` leaves it), and how many times it was started again since the board started |

A service is any app that is running, and any app listed in `init.yaml`. To start another program, type
its name, with `&` to keep the prompt ([The shell](../../../../docs/user/shell.md)).

The status is 0 when the action worked, and also when there was nothing to do: a `start` of a service that
runs, a `stop` of one that does not. `status` gives 0 for a running service and 3 for a stopped one. An
unknown action gives 2, any other failure 1:

| Message | Meaning |
| --- | --- |
| `NAME: unrecognized service` | Nothing with this name is running or listed in `init.yaml` |
| `NAME is this shell` | You cannot stop the shell you are typing in |
| `NAME is still starting, try again` | It is not fully up yet |
| `NAME was started from a shell...` | `restart` only knows what the board started: stop it and type its command again |
| `NAME: out of memory` | Stop another app first |

## Limits

- `--status-all` reads at most 16 running or stopped services, then adds those of `init.yaml`.
- A service that `start` takes from `init.yaml` runs without its `restart:` rule until the board restarts.
- The other options of Linux (`--full-restart`, `--help`, `--version`) are refused by name.
