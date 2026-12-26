# logread

Prints the logs that the system and the apps keep on the SD card.

## Example

```text
$ logread | grep wifi
```

Each line has the time, the board's name, the app with its process number, and the message:

```text
Jan  1 00:00:00 duneos wifi[7]: connected to 'MyNetwork'
```

The time is in UTC. It counts from 1 January 1970 until the board has learned the time from the
network.

## Usage

```text
logread [-f]
```

| Option | What it does |
| --- | --- |
| `-f` | Prints the logs, then keeps showing new lines until you press Ctrl-C |

`logread` prints every log file of `/sd/var/log`, one file after the other in the order of their
names, so the lines are not sorted by time across files. It reads at most 16 files. To read one log
only, use [`cat`](../cat/README.md): `cat /sd/var/log/messages`.

The files are written by [syslogd](../../syslogd/README.md) and by the apps themselves. Without an SD
card there are none, and `logread` says so with status 1: use [`dmesg`](../dmesg/README.md), which shows
the last messages of the system from memory.
