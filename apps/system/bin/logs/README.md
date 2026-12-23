# logs

Lists the log files that apps and services wrote, and prints one of them.

## Example

```text
$ logs
     1204  wifi_daemon.log
      310  battery_daemon.log
$ logs wifi_daemon
```

With no argument, `logs` lists the logs with their size in bytes. With a name, it
prints that log. The `.log` ending is optional.

## Usage

```text
logs [APP]
```

Logs are read from `/sd/log` when a memory card is mounted, and from `/log` in the
board's own flash when there is none. If nothing has been logged yet, `logs` says
so. An unknown name prints `no such log` and returns 1.

The log of the system itself, with the boot messages, is a different thing: see
[`klog`](../klog/README.md).
