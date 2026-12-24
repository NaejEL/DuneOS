# usb_shell

Gives you the shell of the board on your computer, over the USB cable.

It is the shell of the CardPuter and the T-Embed. It starts with the board, and you have nothing to do on the board.

## Example

Plug the board in and open its serial port with a terminal program. On Linux:

```text
screen /dev/ttyACM0 115200
```

Press Enter, and the prompt appears with the current folder:

```text
[/]$ ls /sd
```

On Windows, open the `COM` port of the board with a program such as PuTTY. On any system,
`python tools/dbt.py shell run "ls /sd"` runs one command and shows its answer.

What you can type is described in [The shell](../../../docs/user/shell.md).

## Good to know

- The port also shows the messages of the system, which can land in the middle of what you type. Press Ctrl-L to
  clear the screen.
- Type `exit` and the shell starts again: it is a service. It is the way back into a board that has a problem, so an
  image always restarts it.
- Only one program can use the port at a time. Close your terminal before `dbt` talks to the board.

Boards with another kind of port use [`uart_shell`](../uart_shell/README.md) or
[`jtag_shell`](../jtag_shell/README.md). Over the network, see [`telnetd`](../telnetd/README.md), and on the screen of
the board, [`g_shell`](../../user/g_shell/README.md).
