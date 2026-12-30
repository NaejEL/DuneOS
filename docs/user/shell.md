# The shell

The shell is a command line, like the one on a Linux computer.

```text
$ ls /sd
$ cat /sd/notes.txt
$ snake
```

Every command has a page in [Apps and commands](../apps/index.md). They have the names and the options of
the Linux commands you may know. An option a command does not have is refused with a message, never
taken for something else.

## Open it

From your computer, over the USB cable, with a terminal program: see
[`usb_shell`](../../apps/system/usb_shell/README.md) for the CardPuter and the T-Embed,
[`uart_shell`](../../apps/system/uart_shell/README.md) for the M5Stack Core and
[`jtag_shell`](../../apps/system/jtag_shell/README.md) for the Guition board.

On the board itself, with the [`g_shell`](../../apps/user/g_shell/README.md) app, or over the network with
[`telnetd`](../../apps/system/telnetd/README.md), which asks for the `root` password you set with
[`passwd`](../../apps/system/bin/passwd/README.md).

Type `help` for a reminder.

## Start an app

Type its name. The shell looks for it in `/bin`, then `/sd/bin`, then `/sd/apps`, and
starts the first one it finds. The `.dap` ending is optional. Whatever you type after
the name goes to the app, and the shell waits until the app ends.

```text
$ ping -c 4 1.1.1.1
$ ./tool arg
$ /sd/apps/snake.dap
```

A word with a `/` in it is a path and is used as written. A script ending in `.sh` is
found the same way, see [Shell scripting](shell-scripting.md).

Keys you type while a command runs are kept, and reach the next prompt.

### Words the shell knows itself

These are not apps, so they have no page of their own.

| You type | What happens |
| --- | --- |
| `cd FOLDER` | Go to a folder. `cd` alone goes to the home folder, `/` |
| `pwd` | Show the current folder |
| `echo TEXT` | Print a text |
| `help` | Show a reminder of the commands |
| `exit` | Leave the shell or end a script |
| `jobs`, `wait` | List or wait for what runs [in the background](#run-something-in-the-background) |
| `export NAME=VALUE`, `unset NAME`, `env` | Values that apps receive, such as `PATH`, the folders searched for a command |
| `source FILE` (or `. FILE`) | Run a script in this shell |
| `test` (or `[ ... ]`), `true`, `false` | Conditions, for scripts |
| `set`, `shift`, `local`, `return`, `break`, `continue` | Scripting, see [Shell scripting](shell-scripting.md) |

### Keys

| Key | What it does |
| --- | --- |
| Up, Down | The last 8 lines you typed |
| Tab | Completes a command or a file name. Press it again to see the choices |
| Left, Right, Home, End | Move in the line |
| Ctrl-U, Ctrl-K, Ctrl-W | Erase to the start, to the end, or the word before |
| Ctrl-L | Clear the screen |

## Stop a command

Press **Ctrl-C**. The prompt comes back, with `^C` shown once and status `130` in `$?`.

On a serial console (`uart_shell`, `jtag_shell`) the system itself takes the key from the line, so it stops
the running command whatever it is doing: a program waiting for input (`cat` with no file), `sleep`, a pipeline
(`cat | wc`), a `while` loop. The command and the list, loop or script it was part of end together, also when the
key comes between two commands or while a program is being loaded. A job started
with `&` goes on, and what you type while a command runs waits for the next prompt.

A command normally stops at once, and after one second at the latest. A program that catches `SIGINT` or
`SIGTERM` runs its handler first, but if it does not stop within that second it is ended anyway.

Ctrl-C does nothing in `g_shell`. In the USB and telnet shells it stops a command that is printing or waiting
for time, and a loop of short commands within about a second. A command there never waits for typed input: a program that reads its input (`cat` with no file) gets
end of file at once and ends by itself. From another shell, stop a command that Ctrl-C does not reach:

```text
$ killall ping
```

## Run something in the background

End the line with `&` to keep an app running while you do something else. This is a *job*:

```text
$ sleep 30 &
[1] 23
$ jobs
[1]+  Running                    sleep 30 &
$ kill $!
```

`[1]` is the number of the job and `23` its process number, the one `ps` shows. `$!` stands for the process
number of the last job.

- **What it prints** lands on your screen while you type. To keep it quiet, send it nowhere:
  `wpa_supplicant > /dev/null 2>&1 &`.
- **When it ends**, the shell says so before the next prompt, for example `[1]+  Done` or
  `[1]+  Terminated`.
- **To wait for it**, type `wait`, or `wait %1` for job 1. `$?` is then its result.
- **To stop it**, type `kill` and its process number, or `killall` and its name.
- **At most three jobs** run at a time. One more is refused with `shell: too many jobs`.
- **When you leave the shell**, its jobs end. For a program that must go on, use
  [`start-stop-daemon`](../../apps/system/bin/start-stop-daemon/README.md).

Only an app can be a job: a script, a function or a word of the shell cannot.
[Shell scripting](shell-scripting.md#background-jobs) has the finer points.

## Services

A service is an app that the board starts by itself and that keeps running, such as the launcher or this shell.

| Command | What it does |
| --- | --- |
| `service --status-all` | Lists them |
| `service NAME stop` | Stops one, and keeps it stopped |
| `service NAME start` | Starts it again |
| `service NAME restart` | Stops it and starts it again, after you changed its configuration |
| `service NAME status` | Says whether it runs |

[`service`](../../apps/system/bin/service/README.md) has the details.

`killall NAME` stops a service too, but one that restarts by itself comes back.

## Send the output somewhere else

| You type | What happens |
| --- | --- |
| `ls > /sd/list.txt` | The output goes to a file |
| `ls >> /sd/list.txt` | The output is added at the end of the file |
| `wc < /sd/list.txt` | The command reads the file |
| `ls 2> /sd/errors.txt` | Error messages go to a file |
| `ls > /sd/all.txt 2>&1` | Output and errors go to the same file |
| `dmesg \| grep wifi` | The output of one command feeds the next |

You can chain up to four commands with `|`. Pipes and redirections into `/tmp` have
limits, see [Shell scripting](shell-scripting.md#pipes-and-redirections-into-tmp).

### Set the screen brightness

The shells you use at the board or over a cable (`usb_shell`, `uart_shell`, `jtag_shell`,
`g_shell`) can write the device files, as root does on Linux:

```text
$ cat /sys/class/backlight/backlight0/max_brightness
100
$ echo 60 > /sys/class/backlight/backlight0/brightness
$ cat /sys/class/backlight/backlight0/actual_brightness
60
```

A screen with a switch only reports `1` as its maximum: write `0` or `1`. The same
redirection works inside a loop or a script. The telnet shell may read these files but cannot
write them, and neither can a command that does not declare the right to.

## Know if a command worked

`$?` holds the result of the last command. `0` means it worked.

```text
$ ping -c 1 1.1.1.1
$ echo $?
0
```

| `$?` | Meaning |
| --- | --- |
| `0` | It worked |
| `1` | It failed, or it was not used correctly |
| `2` | Not used correctly, for `grep`, `test`, `sh` and `companion` |
| `126` | The app could not start |
| `127` | No command has this name |
| `130` | You pressed Ctrl-C |
| `132`, `136`, `139` | It crashed: a bad instruction, a division by zero, a bad memory access or a full stack |
| `134` | It gave up on an error of its own (`abort`, a failed `assert`) |
| `137` | It was stopped with `kill -9`, or because it no longer answered |
| `143` | It was stopped with `kill`, `killall` or `service` |

`grep` also returns `1` when nothing matches. An app of your own can return any number.

## When something goes wrong

**`cannot pass arguments (/tmp full, ...)`** - `/tmp` lives in memory, and there is not enough left. The
command did not run. Delete files from `/tmp` or stop an app you do not need, then try again.

**`shell: /path: Permission denied`** - the shell refused to open the target of a redirection:
you are in the telnet shell, or the path is a device this shell may not write. The text after the
path says why, as on Linux.

**`command not found`** - check the spelling, and that the SD card is in. Apps you
added yourself are on the card.

**The board seems frozen** - first press **Ctrl-C**. If the shell does not answer,
open a second shell (over USB, or `g_shell` on the board) and stop the app that hangs:

```text
$ ps
$ killall NAME
```

An app that keeps the processor busy for more than a few seconds makes the board
restart by itself. To restart it by hand, type [`reboot`](../../apps/system/bin/reboot/README.md);
if nothing answers at all, press its reset button or cut its power. A board with a battery goes on running
when you unplug the USB cable.

## Going further

[Shell scripting](shell-scripting.md) covers variables, loops, functions, jobs and script
files.
