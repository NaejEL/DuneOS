# telnetd

Opens the shell of the board to other machines of your network.

> **Warning:** there is no password and nothing is encrypted. Anyone who can reach the board gets a shell. Use
> it only on a network you trust, never on a network you share.

## Example

On the board:

```text
$ telnetd > /dev/null 2>&1 &
$ ifconfig wlan0
```

Then on your computer, with the address `ifconfig` showed:

```text
telnet 192.168.1.50
```

You get the same shell as over USB. To leave, close the connection from your telnet program (Ctrl-], then
`quit`). Typing `exit` ends the service itself, not only your connection.

## Usage

```text
telnetd [-p PORT] [-l /bin/sh] [-F]
```

| Option | What it does |
| --- | --- |
| `-p PORT` | The port to listen on, 23 by default |
| `-l /bin/sh` | Accepted, changes nothing: the program is always the built-in shell |
| `-F` | Accepted, changes nothing: it always stays in the foreground |

It serves one connection at a time: a second one waits for the first to end. What you started with `&` in a
connection ends with it.

It starts listening once the board has a default route, that is once it has joined a network with a router. On a
board that is only an access point it never does.

To have it at every start, list `/bin/telnetd.dap` in the `init.yaml` of your image. It is not in every image.

## Differences from Linux

There is no login and no other program than the shell, and the other options are refused. An encrypted shell
(ssh) does not exist.
