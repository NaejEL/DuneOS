# syslogd and syslog.conf

`syslogd` is the system logger. It follows BusyBox `syslogd`'s name and flags and the `syslog.conf` file format, as a documented subset. It reads the kernel log (`/dev/kmsg`), writes it into log files on the SD card by the rules of `syslog.conf`, and keeps every log file bounded by rotating it.

```text
syslogd [-n] [-O FILE] [-s SIZE] [-b N]
```

| Flag | Meaning |
| --- | --- |
| `-O FILE` | The file that the default rule `*.*` writes to. Default `/var/log/messages`. It must be a name directly under `/var/log`. |
| `-s SIZE` | Rotate a file when it reaches SIZE KiB. Default 128, range 1 to 4096. |
| `-b N` | Keep N rotated files. Default 3, range 0 to 9. With 0 a full file is removed instead of renamed. |
| `-n` | Accepted and ignored: DuneOS daemons always run in the foreground. |

Any other flag, an operand that is not a flag, a flag without its value, or a value out of range is refused with the usage line `usage: syslogd [-n] [-O FILE] [-s SIZE] [-b N]` and exit status 1. A refused `syslog.conf` ends the daemon with exit status 2 after one error line in the kernel log.

## Where the logs live

Logs live on the SD card or nowhere. A log line is never written to the internal flash: each write would cost a flash erase and wear the board.

| Card | What happens |
| --- | --- |
| mounted | The log directory is `/sd/var/log` (a path `/var/log/<name>` in `syslog.conf` or `-O` means `/sd/var/log/<name>`). `syslogd` creates it. |
| absent | `syslogd` stays running and idle: it creates and writes nothing. Apps that log through `dlog` write nothing either, except that warnings and errors go to the kernel ring, which you read with `klog`; info lines are dropped. |
| ejected later | `syslogd` stops reading the kernel log and writes nothing until the card is back. |

Read the files with `logread` or `cat /sd/var/log/messages`. `logread` prints every log in the directory, rotated ones included.

`wpa_supplicant`, `kb_iomatrix` and `iconcache` log to the kernel ring only (errors and warnings always, info lines only with a card mounted); `syslogd` collects those lines into `messages`, tagged with the app's name.

An app that logs through `dlog` writes its own `/sd/var/log/<app>.log` in the same line format. `syslogd` rotates those files too, by the same `-s` and `-b`. When the directory exceeds 4 MiB, `syslogd` deletes rotated files (`<name>.0`, `.1`...) until it is under the cap.

A repeated fault (a failed connect, a failed scan, a failed clock sync) is logged a bounded number of times, three, until the next success. A log is therefore never filled by a loop that fails every few seconds.

## Line format

```text
Jan  1 00:00:00 duneos wifi[7]: connected to 'MyNetwork'
```

`Mmm dd hh:mm:ss <host> <tag>[<pid>]: <message>`, the BSD syslog line. Details:

- The time is the wall clock in UTC. Before `ntpd` has set the clock, it counts from 1 January 1970.
- `<host>` is the first word of `/etc/hostname`, else `duneos`.
- `<tag>` is the app that logged. Kernel lines carry the tag the kernel gave them, `kernel` when it gave none. A line the kernel logger wrote has no `[<pid>]`.

## Where the configuration is

`/data/syslogd/syslog.conf` if it is a regular file, else `/etc/syslog.conf`. The whole file wins: the two are never merged. With neither file, `syslogd` runs one rule, `*.*` to the `-O` file. A file that is empty or has only comments leaves that default rule.

Edit it on the device and restart the daemon:

```text
mkdir /data/syslogd
nano /data/syslogd/syslog.conf
restart syslogd
```

## syslog.conf

One rule per line: `<selector> <file>`. `#` starts a comment, blank lines are skipped, a trailing CR is stripped. At most 8 rules, 95 characters a line, 512 bytes in the file.

```text
*.*         /var/log/messages
kern.err    /var/log/kern
daemon.warning /var/log/daemon
```

| Part | Accepted |
| --- | --- |
| facility | `*` (any), `kern`, `user`, `daemon` |
| priority | `*` (everything), `err`, `warning`, `info`, `debug`. `.err` takes errors, `.warning` takes warnings and errors, `.info` and `.debug` take more. |
| file | a name directly under `/var/log`: `/var/log/<name>`, no sub-directory, not starting with a dot, under 48 characters |

A record goes to every rule that matches it.

### Refused constructs

A refused file is refused whole, with one error line naming the line number and the offending word, never the rest of the line. The daemon then exits with status 2.

| Construct | Message |
| --- | --- |
| another facility (`mail.*`, `auth.*`, `local0.*`) or priority (`notice`, `crit`) | `syslog.conf: line N: unsupported selector 'mail.*'` |
| a selector list, `;`, `,`, `!` or `=` in the selector (`kern,user.*`, `*.=err`, `*.!err`) | `syslog.conf: line N: unsupported selector '<selector>'` |
| a remote action (`@host`), a pipe, a console or a user list | `syslog.conf: line N: unsupported action '@host'` (any other action prints `'?'`) |
| a file outside `/var/log`, in a sub-directory, or a name too long | `syslog.conf: line N: the file must be directly under /var/log: <file>` |
| a selector with no file | `syslog.conf: line N: no file for selector '<selector>'` |
| two words after the selector | `syslog.conf: line N: more than one action on '<selector>'` |
| more than 8 rules | `syslog.conf: line N: too many rules` |
| a line over the length limit | `syslog.conf: line N: line too long` |
| the YAML keys of the previous logger: `file_cap_kb`, `dir_cap_kb`, `interval_s` | `syslog.conf: line N: the old YAML keys are gone; use syslogd -s SIZE (KiB) and -b N` |

## Deviations from Linux

| What | Linux | DuneOS |
| --- | --- | --- |
| `/dev/log` | an `AF_UNIX` datagram socket apps write to | none: DuneOS has no `AF_UNIX` socket, and a device node would cost a kernel driver and a ring in internal RAM. Apps log through `dlog`, which writes the same line format into their own file. `syslogd` carries the kernel log. |
| Where the logs are | `/var/log` on the root file system | `/sd/var/log` on the card, nothing without one (flash erase wear) |
| Facilities and priorities | all of them | `*`, `kern`, `user`, `daemon`; `*`, `err`, `warning`, `info`, `debug` |
| Actions | files, remote hosts, pipes, consoles | files directly under `/var/log` |
| Rotation | `logrotate` or `-s`/`-b` on BusyBox | `-s`/`-b` as BusyBox, checked every 30 seconds, applied to every log in the directory |
| Daemonising | forks, `-n` stays in the foreground | always the foreground; `-n` accepted |
| Process id of kernel lines | the kernel has none | omitted |
