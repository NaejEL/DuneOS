# uart_shell

Gives you the shell of the board through its serial port, on boards with a USB-to-serial chip.

It is the shell of the M5Stack Core and of the KinCony A16. It starts with the board.

## Example

Plug the board in and open its port at 115200 bauds. On Linux, with the name of
[the port you found](../../../docs/user/flashing.md#finding-your-serial-port) in place of `PORT`:

```text
screen PORT 115200
```

Press Enter to get the prompt. What you can type is described in [The shell](../../../docs/user/shell.md).

It works like [`usb_shell`](../usb_shell/README.md), whose page has the rest. Opening the port can restart the board:
the wires that `esptool` uses to reset it are on the same chip.
