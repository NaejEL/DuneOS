# g_shell

Gives you the shell on the board's own screen, so you can type commands without a PC.

## Example

Open **g_shell** from the launcher. It needs a board with a keyboard. Type a command and press Enter:

```text
g_shell  /sd
DuneOS g_shell - type 'help', Esc to exit
$ ls
apps
music
$ free
```

The output scrolls in the area above the input line. It starts in `/sd`.

## What it needs

A board with a keyboard, such as the CardPuter. A board with only a wheel and buttons cannot drive it, and the launcher marks it there. It has no on-screen keyboard: the keys you type come from the board's own keyboard.

## Keys

| Key | What it does |
| --- | --- |
| Tab | Completes a command or file name. Press Tab again to list the choices when there are several. |
| Up, Down | Walk through the last 16 commands. |
| Enter | Runs the line. |
| Esc, or the command `exit` | Quits back to the launcher. |

`clear` empties the screen. Every other command is the same as in the [shell](../../../docs/user/shell.md). The screen keeps the last 24 lines of output.

## Notes

* There is no Ctrl-C. To stop a command that hangs, run [`kill`](../../system/bin/kill/README.md) with its name from another shell.
* The line is at most 64 characters.
* Do not start it from `init.yaml` next to other apps that draw on the screen: they share one display.
