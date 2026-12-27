# dmesg

Prints the kernel log, the messages the system wrote about itself since it started.

## Example

```text
$ dmesg
[    0.412000] duneos/vfs: LittleFS mounted at / (root)
[    0.455000] duneos/vfs: SD mounted at /sd — SA02G 1.8 GB
[    0.460000] duneos/devfs: /dev ready (18 devices)
[    0.571000] duneos/init: starting service '/bin/usb_shell.dap' (restart=1)
```

This is a few lines of a longer log.

Read it when something does not start: the reason is usually one line here. Each line begins with the
seconds since the board started, then the part of the system that wrote it, such as `duneos/vfs`.

## Usage

```text
dmesg [-rtwx] [-l LEVEL[,LEVEL...]]
```

| Option | What it does |
| --- | --- |
| `-l LEVEL,...` | Only the lines of these levels: `err`, `warn` or `info` (the other names of Linux are accepted, nothing here uses them). `err+` adds the graver levels, `+err` the lesser ones |
| `-x` | Writes the level at the start of each line |
| `-t` | Leaves out the time |
| `-w` | Goes on with each new line, until Ctrl-C |
| `-r` | The level as a number, `<4>`. Not with `-t` or `-x` |

Without `-w`, it prints the whole log, oldest line first, then returns. To look for one thing, pipe it:
`dmesg | grep sd` (see [`grep`](../grep/README.md)). Debug lines are never kept in this log.

The other options of Linux are refused by name: `-c` and `-C` (the log cannot be cleared), `-n` (there is no
console level), `-T` (no calendar dates) and the long forms.

## Why the board restarted

`dmesg` shows this start only, and its line `previous reset: ...` gives the reason of a crash. The last
messages before the restart are in a file, as on Linux:

```text
$ cat /sys/fs/pstore/console-ramoops-0
```

The file exists on the ESP32-S3 and ESP32 boards after a warm restart or a crash, not after a full power
cycle. New messages slowly take its place, until it is gone. When [`syslogd`](../../syslogd/README.md) runs
with a card, it copies the file to its log at each start. An ESP32-P4 board keeps nothing across a restart.

## How much it keeps

The log is a ring: when it is full, the newest lines replace the oldest. It holds 7680 bytes on the ESP32-S3
and ESP32, the previous start's lines included, and 16384 bytes on the ESP32-P4.

Logs written by apps and services are a different thing: see
[`logread`](../logread/README.md).
