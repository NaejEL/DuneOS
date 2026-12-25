# telnetd

Opens the shell of the board to other machines of your network, after a login.

> **Warning:** telnet sends everything in clear, **the password included**. Anyone who can listen on the
> network can read it. Use `telnetd` only on a network you trust and never on one you share. For anything
> else, wait for an encrypted shell (ssh), which does not exist yet.

## Example

Set a password once, on the shell of the board (USB or serial):

```text
$ passwd
New password:
Retype new password:
password updated
$ telnetd > /dev/null 2>&1 &
$ ifconfig wlan0
```

Then on your computer, with the address `ifconfig` showed:

```text
telnet 192.168.1.50
login: root
Password:
```

You get the same shell as over USB. To leave, close the connection from your telnet program (Ctrl-], then
`quit`). Typing `exit` ends the service itself, not only your connection.

## Usage

```text
telnetd [-p PORT] [-b ADDR] [-l /bin/login] [-F]
```

| Option | What it does |
| --- | --- |
| `-p PORT` | The port to listen on, 23 by default |
| `-b ADDR` | Listen on this IPv4 address only, for instance the board's own access point; by default every address |
| `-l /bin/login` | Accepted, changes nothing: the program run on each connection is always `/bin/login`. `-l /bin/sh` (a shell with no login) is refused |
| `-F` | Accepted, changes nothing: it always stays in the foreground |

## The password

`telnetd` does not start while no password is set: it prints one line, `telnetd: no password set, run passwd
first`, and ends with status 0, so a board that has never had a password boots cleanly (the `cardputer-net`
profile starts it with `restart: on-failure`, which relaunches a crash but not a clean end). There is no default
password. See [passwd](../bin/passwd/README.md); the password lives in
`/data/etc/shadow` and survives a new image. A board that started `telnetd` at every boot and has never had a
password therefore stops offering telnet until you run `passwd` and start it again: `start` only relaunches what `stop` stopped, so after the clean end type
`start-stop-daemon -S -b -x /bin/telnetd` (with `-- -p PORT` for another port), or reboot. A password file that holds no complete hash counts as no password. A `$6$` hash with a `rounds=` outside 1000 to
20000 is not complete either (a hash of 20000 rounds takes about 3 s on the board).

`login` is started from the fixed path `/bin/login`, with no search: it must be in the flash image next to
`telnetd`. A `-full` profile carries `login` on the SD card, where `telnetd` does not look for it.

For each connection `telnetd` runs [login](../bin/login/README.md) and starts the shell only when it
succeeds:

- Three wrong passwords close the connection.
- The wrong passwords are counted across connections. From the third, a new connection is answered
  `Try again later` and closed for 2 seconds, then 4, 8, ... up to 60 seconds after the last failure. A right
  password, or ten quiet minutes, starts the count again.
- A client that does not log in within 60 seconds is dropped.

It serves one connection at a time: a second one waits for the first to end. This means a stranger who keeps
connecting and failing can keep you waiting too; use `-b` to listen on a network only you reach. What you
started with `&` in a connection ends with it.

From a telnet session, `passwd` asks the current password first.

It starts listening once the board has a default route, that is once it has joined a network with a router. On a
board that is only an access point it never does.

To have it at every start, list `/bin/telnetd.dap`, `/bin/login.dap` and `/bin/passwd.dap` in the image
(`login` is needed by every connection). It is not in every image.

## Differences from Linux

There is one user, `root`, and no other program than the built-in shell. The other options of BusyBox's
`telnetd` are refused, and an encrypted shell (ssh) does not exist.
