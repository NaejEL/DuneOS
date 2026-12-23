# ps

Shows the apps that are running and how much memory each one reserves and really uses.

## Example

```text
$ ps
NAME             DATA   STACK use/rsv     HEAP use/rsv
uart_shell       2048     1812/8192          312/4096
wifi_daemon      1536     2210/6144          904/8192
----
total            3584     4022/14336        1216/12288
```

Each line is one running app. All numbers are bytes.

## Usage

```text
ps
```

`ps` takes no options or arguments. It lists at most 16 apps.

| Column | Meaning |
| --- | --- |
| `NAME` | The app's name. Give this name to [`kill`](../kill/README.md), [`stop`](../stop/README.md) or [`restart`](../restart/README.md). |
| `DATA` | Memory the app holds for its variables. |
| `STACK use/rsv` | Stack in use now, and the stack reserved for the app. |
| `HEAP use/rsv` | Memory the app has allocated, and the memory reserved for it. |

The last line adds up each column. A large gap between used and reserved
is memory the app could give back with smaller values in its manifest.

See also [`free`](../free/README.md) for the memory of the whole board and
[`services`](../services/README.md) for the restart policy of each app.
