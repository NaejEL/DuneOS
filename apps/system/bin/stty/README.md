# stty

Show or change a serial line, with the operands and text of Linux's `stty`.

## Usage

```text
stty [-F DEVICE] [SPEED | raw | sane | -a]
```

- no operand: the speed and the line, as `stty` prints them;
- `-a`: every flag;
- `SPEED`: a baud rate, up to 5000000;
- `raw`, `sane`: the usual flag sets.

Without `-F` it uses the shell's console (`TTY`). A change prints nothing, because its reply
would travel at a rate the other end may not have yet. Any other option is refused by name.

See also: [rb](../rb/README.md), [rx](../rx/README.md).
