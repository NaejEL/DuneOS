# The shell

The shell is a command line, like the one on a Linux computer.

```text
$ ls /sd
$ cat /sd/notes.txt
$ snake
```

Open it from your PC over the USB cable, or on the board itself with the `g_shell`
app. Type `help` for a reminder. Every command has a page in
[Apps and commands](../apps/index.md).

## Start an app

Type its name. The shell looks for it in `/bin`, then `/sd/bin`, then `/sd/apps`, and
starts the first one it finds. The `.dap` ending is optional. Whatever you type after
the name goes to the app, and the shell waits until the app ends.

```text
$ ping 1.1.1.1
$ ./tool arg
$ /sd/apps/snake.dap
```

A word with a `/` in it is a path and is used as written. A script ending in `.sh` is
found the same way, see [Shell scripting](shell-scripting.md).

Keys you type while a command runs are kept, and reach the next prompt.

If the shell cannot hand the arguments to the app because `/tmp` is full, it prints
`cannot pass arguments (/tmp full ...) - command not run` and `$?` is 126. Delete
something from `/tmp` and try again.

### Words the shell knows itself

These are not apps, so they have no page of their own.

| You type | What happens |
| --- | --- |
| `cd FOLDER` | Go to a folder |
| `pwd` | Show the current folder |
| `echo TEXT` | Print a text |
| `help` | Show a reminder of the commands |
| `exit` | Leave the shell or end a script |
| `source FILE` (or `. FILE`) | Run a script in this shell |
| `test` (or `[ ... ]`), `true`, `false` | Conditions, for scripts |
| `set`, `shift`, `local`, `return`, `break`, `continue` | Scripting, see [Shell scripting](shell-scripting.md) |

## Stop a command

Press **Ctrl-C**.

`g_shell` has no Ctrl-C. Stop the command from another shell instead:

```text
$ ps
$ kill ping
```

A command normally stops at once, and after one second at the latest. A program that catches `SIGINT` or `SIGTERM` runs its handler first, but if it does not stop within that second it is ended anyway.

## Run something in the background

End the line with `&` to keep an app running while you do something else:

```text
$ wifi_daemon &
[bg] wifi_daemon
$ ps
$ stop wifi_daemon
```

What a background app prints is not shown. It reads its arguments when it starts: a
command you type straight afterwards can overwrite them, so give it a moment.

A line with several commands and an `&` is a job of the shell. Up to three jobs run at
the same time, and a job lives as long as the line that started it. The rules are in
[Shell scripting](shell-scripting.md#jobs-in-full).

## Send the output somewhere else

| You type | What happens |
| --- | --- |
| `ls > /sd/list.txt` | The output goes to a file |
| `ls >> /sd/list.txt` | The output is added at the end of the file |
| `wc < /sd/list.txt` | The command reads the file |
| `ls 2> /sd/errors.txt` | Error messages go to a file |
| `ls > /sd/all.txt 2>&1` | Output and errors go to the same file |
| `klog \| grep wifi` | The output of one command feeds the next |

You can chain up to four commands with `|`. Pipes and redirections into `/tmp` have
limits, see [Shell scripting](shell-scripting.md#pipes-and-redirections-into-tmp).

## Know if a command worked

`$?` holds the result of the last command. `0` means it worked.

```text
$ ping 1.1.1.1
$ echo $?
0
```

| `$?` | Meaning |
| --- | --- |
| `0` | It worked |
| `1` | It failed, or most commands: it was not used correctly |
| `2` | Not used correctly, for `grep`, `test`, `iw`, `ifconfig`, `sd` and `sh` |
| `126` | The app could not start |
| `127` | No command has this name |
| `130` | You pressed Ctrl-C |
| `143` | It was stopped with `kill` |

`grep` also returns `1` when nothing matches.

## When something goes wrong

**`/tmp full`** - `/tmp` lives in memory, and there is not enough left. Delete files
from `/tmp`, stop an app you do not need, or write to `/sd` instead.

**`command not found`** - check the spelling, and that the SD card is in. Apps you
added yourself are on the card.

**"already running"** - an app runs only once at a time. If you have just stopped it,
wait a second and try again.

**The board seems frozen** - first press **Ctrl-C**. If the shell does not answer,
open a second shell (over USB, or `g_shell` on the board) and stop the app that hangs:

```text
$ ps
$ kill NAME
```

An app that keeps the processor busy for more than a few seconds makes the board
restart by itself. To restart it by hand, type [`reboot`](../../apps/system/bin/reboot/README.md);
if nothing answers at all, unplug the USB cable and plug it in again.

## Going further

[Shell scripting](shell-scripting.md) covers variables, loops, functions, jobs and script
files.
