# passwd

Sets the password of the board's one user, `root`, which `telnetd` asks for before it opens a shell.

## Example

On the shell of the board (USB, serial):

```text
$ passwd
New password:
Retype new password:
password updated
```

Nothing you type is shown. From a telnet session it first asks the current password. That question guards against
a mistake (a session left open, a wrong terminal); it is not a barrier, because whoever holds a logged-in session
already holds the shell and can replace the password file:

```text
$ passwd
Current password:
New password:
Retype new password:
password updated
```

Until a password is set, [telnetd](../../telnetd/README.md) refuses to start. There is no default password.

## Usage

```text
passwd [root]
```

The only user is `root`. The password must not be empty and must be at most 63 bytes. The two entries must be
the same, or nothing is changed. `passwd -d` (delete the password) is refused: it would leave the account open
to anyone, and Linux's `passwd -d` does just that.

If the password file cannot be read (any error other than "not found"), `passwd` stops and changes nothing, so
the other lines of the file are never dropped. A file larger than 1024 bytes is refused, never cut.

## Where the password is kept

The password is stored as a salted `$6$` hash (sha512crypt, 5000 rounds), in the format of Linux's
`/etc/shadow`: any Linux tool can read the file, and a hash made by `openssl passwd -6` can be pasted in. A
pasted hash may carry `rounds=N` from 1000 to 20000; any other value (or a malformed one) is not a usable hash,
and `telnetd` then counts the account as having no password. The hash takes about 0.6 s at the default 5000 rounds.

| File | Content |
| --- | --- |
| `/data/etc/shadow` | The hash. Written by `passwd`, kept when you flash a new image. |
| `/data/etc/passwd` | `root:x:0:0:root:/:/bin/sh`, written the first time. |
| `/etc/shadow` | Read only when `/data/etc/shadow` does not exist. An image never ships one. |

The file is replaced in one step (written beside it, then renamed), so a power cut leaves the old or the new
file, never half of one. Hashing the password takes under a second on the board.

## Differences from Linux

- Only `root` exists. There are no other users and no groups.
- `-d`, `-l`, `-u`, `-e` and the other options are refused.
- It needs a terminal: run it from a shell, not from a script or a pipe. Ctrl-C stops it and the password is never shown.
- A telnet session asks the current password because anyone who can reach the board could otherwise change it;
  on the USB or serial shell, whoever holds the cable is not asked.
