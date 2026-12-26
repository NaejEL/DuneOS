# jtag_shell

Gives you the shell of the board over the chip's own USB serial port, on boards that use it for their console.

It is the shell of the boards that keep the chip's USB-JTAG port. It starts with the board.

## Example

Plug the board in and open its port. On Linux:

```text
screen /dev/ttyACM0 115200
```

Press Enter to get the prompt. What you can type is described in [The shell](../../../docs/user/shell.md), and
[`usb_shell`](../usb_shell/README.md) has the rest.

> **Warning:** Ctrl-C does not stop a command here. A command that never ends, such as `ping` without `-c`, can only
> be stopped from another shell, with [`killall`](../bin/killall/README.md). Give `ping` a count, or start the command
> with `&`.
