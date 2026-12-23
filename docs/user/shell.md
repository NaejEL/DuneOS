# The shell

The shell is a command line, like the one on a Linux computer.

```text
$ ls /sd
$ cat /sd/notes.txt
$ snake
```

Open it from your PC over the USB cable, or on the board itself with the `g_shell`
app. Type `help` for a reminder. Every command is listed in [Commands](commands.md).

## Stop a command

Press **Ctrl-C**.

`g_shell` has no Ctrl-C. Stop the command from another shell instead:

```text
$ ps
$ kill ping
```

A command normally stops at once, and after one second at the latest.

## Run something in the background

Use `run -b` for an app that should keep running while you do something else:

```text
$ run -b wifi_daemon
[bg] wifi_daemon
$ stop wifi_daemon
```

What a background app prints is not shown.

## Send the output somewhere else

| You type | What happens |
| --- | --- |
| `ls > /sd/list.txt` | The output goes to a file |
| `ls >> /sd/list.txt` | The output is added at the end of the file |
| `wc < /sd/list.txt` | The command reads the file |
| `ls 2> /sd/errors.txt` | Error messages go to a file |
| `ls > /sd/all.txt 2>&1` | Output and errors go to the same file |
| `klog \| grep wifi` | The output of one command feeds the next |

You can chain up to four commands with `|`.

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
| `1` | It failed |
| `2` | The command was not used correctly |
| `126` | The app could not start |
| `127` | No command has this name |
| `130` | You pressed Ctrl-C |
| `143` | It was stopped with `kill` |

## Jobs

*On boards with PSRAM, such as the T-Embed.*

End a line with `&` to get the prompt back while it works. `jobs` lists what is
running, and `wait` waits for it to finish:

```text
$ ls /sd/photos | wc -l > /tmp/count &
[1] 17
$ wait %1
$ cat /tmp/count
```

Up to three jobs run at the same time.

## When something goes wrong

**`/tmp full`** — `/tmp` lives in memory, and there is not enough left. Delete files
from `/tmp`, stop an app you do not need, or write to `/sd` instead.

**`command not found`** — check the spelling, and that the SD card is in. Apps you
added yourself are on the card.

**"already running"** — an app runs only once at a time. If you have just stopped it,
wait a second and try again.

## Going further

[Shell scripting](shell-scripting.md) covers variables, loops, functions and script
files.
