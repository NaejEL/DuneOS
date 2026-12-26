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

Ctrl-C stops the running command, as on the serial shell: the system takes the key from the port, whoever is reading.
