# klog

Prints the kernel log, the messages the system wrote about itself since it started.

## Example

```text
$ klog
[I][duneos/vfs] LittleFS mounted at / (root)
[I][duneos/vfs] LittleFS mounted at /data
[I][duneos/vfs] SD mounted at /sd — SA02G 1.8 GB
[I][duneos/tmpfs] /tmp ready (16 file slots, heap-backed)
[I][duneos/devfs] /dev ready (18 devices)
[I][duneos] DuneOS 0.18.0 (ABI v18)
[I][duneos/init] starting service '/bin/usb_shell.dap' (restart=1)
```

This is a few lines of a longer log.

Read it when something does not start: the reason is usually one line here.
Each line begins with a level (`I` information, `W` warning, `E` error) and a
tag naming the part of the system that wrote it, such as `duneos/vfs`.

## Usage

```text
klog
```

`klog` takes no argument. It prints the whole log, oldest line first, then returns.
To look for one thing, pipe it: `klog | grep sd` (see [`grep`](../grep/README.md)).
Debug lines are never kept in this log.

## How much it keeps

The log is a ring: when it is full, the newest lines replace the oldest.

| Board | Size | After a restart |
| --- | --- | --- |
| ESP32-S3 and plain ESP32 boards (CardPuter, T-Embed, M5Stack Core, KinCony A16) | 7680 bytes | Kept across a warm restart or a crash reboot. The next boot shows the old lines first, then `--- ring kept from previous boot ---`. A full power cycle starts it empty. |
| Other boards (ESP32-P4) | 16384 bytes | Not kept: each boot starts with an empty log. |

Because the old lines survive a crash, `klog` right after a reboot often shows
why the board restarted, including the error text of a failed assertion.

Logs written by apps and services are a different thing: see
[`logread`](../logread/README.md).
