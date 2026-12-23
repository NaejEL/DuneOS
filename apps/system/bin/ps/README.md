# ps

Shows the apps that are running and how much memory each one reserves and really uses.

## Example

```text
$ ps
NAME             DATA   STACK use/rsv     HEAP use/rsv
launcher          7148     3312/5552        164/6144
ps                 292     2992/6528          0/8192
battery_daemon     328     1536/4192          0/0
btn_gpio            60     1152/3744          0/0
uart_shell       11116     4720/11264         0/0
----
total            18944    13712/31280       164/14336
```

This is an M5Stack Core. Each line is one running app, `ps` itself included. All numbers are bytes.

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
