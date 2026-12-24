# kill

Stops a running app by its process number.

## Example

```text
$ ps
  PID USER       TIME COMMAND
    2 root       0:00 usb_shell
   11 root       0:00 snake
$ kill 11
```

It prints nothing when it worked. To stop an app by its name, use
[`killall`](../killall/README.md).

## Usage

```text
kill [-s SIGNAL | -SIGNAL | -n NUMBER] PID...
kill -l [NUMBER]
```

| Signal | What it does |
| --- | --- |
| `TERM` (15), the default | Asks the app to stop |
| `INT` (2) | The same, as Ctrl-C does |
| `KILL` (9) | The same: it is not stronger here |
| `0` | Sends nothing, only checks that the process exists |

`kill -l` lists the signals. Any other signal is refused with `unsupported signal`.

## How an app stops

The app leaves at the next moment it waits for something, most often at once. If it has not left after
one second it is ended anyway. If you stop an app the launcher opened, you are back in the launcher.

A service that restarts by itself (see [`services`](../services/README.md)) comes back after a `kill`.
To keep it down, use [`stop`](../stop/README.md).

| Message | Meaning |
| --- | --- |
| `(PID) - No such process` | Nothing runs under this number |
| `(PID) - Operation not permitted` | You cannot stop the shell you are typing in |
| `(PID) - still starting, try again` | The app is not fully up yet |
| `bad pid 'NAME'` | `kill` takes a number |

Each of these ends with status 1.

`kill $!` stops the job you started last with `&`, see
[The shell](../../../../docs/user/shell.md#run-something-in-the-background).
