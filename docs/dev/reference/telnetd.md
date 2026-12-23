# telnetd

`telnetd` is the network login service: it accepts a TCP connection and gives it the DuneOS shell, with the editor, pipes, scripting and every tool working as on a serial console. It follows BusyBox `telnetd`'s name and flags.

```text
telnetd [-p PORT] [-l /bin/sh] [-F]
```

| Flag | Meaning |
| --- | --- |
| `-p PORT` | The TCP port. Default 23, range 1 to 65535. |
| `-l PROG` | The program to run for a login. Only `/bin/sh` is accepted, and it means the built-in shell. |
| `-F` | Accepted and ignored: DuneOS daemons always run in the foreground. |

Any other flag, a flag without its value, a port that is not a number in range, or any other `-l` program is refused with `usage: telnetd [-p PORT] [-l /bin/sh] [-F]` and exit status 1. There is no configuration file: the daemon has no setting to store.

## What it does

1. It waits until an interface has an IP address (WiFi or Ethernet), then listens on that port on every interface.
2. It serves one connection at a time. A second client waits until the first one leaves.
3. The connection gets the built-in shell. A client that closes the connection ends the session and its `&` jobs, and the daemon accepts the next.

To start it on the device, or on another port:

```text
telnetd -p 2323 &
```

An image that starts it at boot lists `/bin/telnetd.dap` in its `init.yaml`, which runs it on port 23.

## Security

The connection is cleartext and has no login: anyone who can reach the board's address on the port gets a shell with the permissions of the shell app. Use it on a trusted LAN only, and do not start it on an access point you share. An encrypted shell is not provided.

## Deviations from Linux

| What | Linux | DuneOS |
| --- | --- | --- |
| `-l` | any login program | only `/bin/sh`, the built-in shell: another program cannot own a socket as its console |
| Login | runs `login`, asks for a password | no login, no password |
| Other flags (`-b`, `-i`, `-K`, `-f`, `-w`) | accepted | refused |
| Concurrent sessions | one process per connection | one session at a time |
| Foreground | forks unless `-F` | always the foreground; `-F` accepted |
