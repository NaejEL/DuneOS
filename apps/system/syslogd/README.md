# syslogd

Keeps the messages of the system in log files on the SD card.

## Example

The full images start it with the board. Read the log with:

```text
$ logread | grep wifi
$ tail -f /sd/var/log/messages
```

A line looks like this: the time in UTC, the name of the board, the app and its process number, the message.

```text
Jan  1 00:00:00 duneos wifi[7]: connected to 'MyNetwork'
```

`syslogd` looks for new messages every 30 seconds, so a line can take that long to appear. For the latest
ones, use [`dmesg`](../bin/dmesg/README.md).

## Where the logs are

In `/sd/var/log`, and nowhere else: without a card, nothing is written, because writing logs would wear out
the board's own flash. When the card comes back, it goes on.

At each start it also copies the last messages of the previous one, when the board kept them
([`/sys/fs/pstore`](../bin/dmesg/README.md#why-the-board-restarted)), so the reason of a crash reaches the card.

The files stay small: a file that reaches 128 KiB becomes `messages.0`, and three old files are kept.

An app can also keep a log of its own, `/sd/var/log/APP.log`. The app looks after that one itself: at 64 KiB
it becomes `APP.log.0`.

## Usage

```text
syslogd [-n] [-O FILE] [-s SIZE] [-b N]
```

| Option | What it does |
| --- | --- |
| `-O FILE` | The file to write, `/var/log/messages` by default. It must be directly in `/var/log` |
| `-s SIZE` | Start a new file at this size, in KiB: 1 to 4096, 128 by default |
| `-b N` | Keep this many old files: 0 to 9, 3 by default |
| `-n` | Accepted, changes nothing: it always stays in the foreground |

`/var/log` in an option or in the configuration means `/sd/var/log`.

## The configuration file

You need one only to sort messages into several files. It is `/data/syslogd/syslog.conf`, else
`/etc/syslog.conf`:

```text
*.*             /var/log/messages
kern.err        /var/log/kern
daemon.warning  /var/log/daemon
```

Each line says which messages go to which file. After a change, type `service syslogd restart`.

| Part | Values |
| --- | --- |
| Who, before the dot | `*` (everyone), `kern`, `user`, `daemon` |
| How serious, after the dot | `*` (everything), `err`, `warning`, `info`, `debug`. Each one also takes what is more serious |
| Where | A name directly in `/var/log`, under 48 characters |

At most 8 lines, and 399 bytes for the whole file: what is beyond is not read. A line it does not understand
refuses the whole file, and `syslogd` ends with status 2:

```text
syslog.conf: line 3: expected 'facility.level /var/log/file' (sizes: syslogd -s, -b)
```

## Differences from Linux

- The logs are on the card, or nowhere.
- There is no `/dev/log`: apps write their own file, and `syslogd` carries the messages of the kernel and of
  the services.
- A log can only go to a file: not to another machine, a console or a program.
- The board's name in each line is the first word of `/etc/hostname`, `duneos` without that file.
