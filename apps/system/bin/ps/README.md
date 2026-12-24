# ps

Lists the apps and services that are running.

## Example

```text
$ ps
  PID USER       TIME COMMAND
    2 root       0:00 usb_shell
   11 root       0:00 snake
```

`PID` is the number [`kill`](../kill/README.md) takes, and `COMMAND` the name
[`killall`](../killall/README.md) takes. The command you are typing is listed too.

## Usage

```text
ps [-o COLUMN,COLUMN...]
```

`-o` chooses the columns: `pid`, `ppid`, `user`, `time`, `comm` and `args`. For example,
`ps -o pid,comm`.

Some columns are there so that scripts written for Linux work, and always say the same thing: `USER` is
`root`, `TIME` is `0:00` and `PPID` is `1`, because the board has no users and does not count the
processor time of each app. `ps aux` is refused.

## The memory of one app

```text
$ cat /proc/11/status
```

`VmData`, `VmStk` and `VmHeap` are what the app reserved, `StkUsed` and `HeapUsed` what it used of it.
[`free`](../free/README.md) shows the memory of the whole board.
