# killall

Stops every running app that has a given name.

## Example

```text
$ sleep 60 &
[1] 23
$ killall sleep
```

It prints nothing when it worked; the shell then reports the end of the job before the next prompt. The
name is the one [`ps`](../ps/README.md) shows in its `COMMAND`
column.

## Usage

```text
killall [-SIGNAL] NAME...
```

Without a signal it sends `TERM`. The signals are those of [`kill`](../kill/README.md): `INT`, `TERM`
and `KILL`, by name or by number, and `0` only checks that the app is running.

A service that restarts by itself comes back after a `killall`. To keep it down, use
[`service NAME stop`](../service/README.md).

| Message | Meaning |
| --- | --- |
| `NAME: no process killed` | No running app has this name |
| `(PID) - Operation not permitted` | You cannot stop the shell you are typing in |
| `(PID) - still starting, try again` | The app is not fully up yet |

Each of these ends with status 1. At most 32 names are accepted in one call.
