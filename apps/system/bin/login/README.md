# login

Asks for a user name and a password and checks them. [telnetd](../../telnetd/README.md) runs it on every
connection and opens the shell only when it succeeds.

## Example

What a telnet client sees:

```text
login: root
Password:
```

Nothing is shown for the password. After three wrong passwords the connection closes.

## Usage

```text
login [USER]
```

With a user name it asks only for the password. The other options of Linux's `login` (`-f`, `-h`, `-p`) are
refused. It ends with status 0 when the password is right and with a non-zero status otherwise; the status
carries the number of wrong passwords, which `telnetd` uses for its delays.

It reads and writes its standard input and output, which `telnetd` points at the connection. Run by hand
from a shell it has no terminal to read, so it ends at once.

## What it does with a login

- Three tries, then it ends. 2 seconds pass after each wrong password.
- A client that does nothing for 60 seconds is dropped, so a silent connection never holds the one slot of
  `telnetd` for long.
- A wrong password, an unknown user and a locked account are told apart by nobody: the same work is done and
  the same message is printed.
- Nothing typed is written anywhere: not echoed, not logged.
- A password of more than 63 bytes is refused, not cut.

The password file is described on the [passwd](../passwd/README.md) page. `login` is a program of its own, not
part of `telnetd`, so the hashing code (about 4 KiB) and its 1.4 KiB of stack exist only while someone logs in.

`login` must sit in the flash image next to `telnetd`, which starts it from the fixed path `/bin/login`; a copy on the SD card is not used. A stored hash with `rounds=` outside 1000 to 20000 never matches.
