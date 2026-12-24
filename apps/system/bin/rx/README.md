# rx and rb

Receive files on the shell's serial console, `rx` as BusyBox does and `rb` as `lrzsz` does on Linux.

- `rx FILE` receives one file with XMODEM (CRC). Exit status 0 on success, 1 on failure.
  XMODEM has no length: three or more `0x1A` bytes at the end of the last block are removed
  (the BusyBox rule), so a file that really ends in one or two `0x1A` bytes keeps them, and a
  file that ends in three or more loses them. Use `rb` when the exact length matters.
- `rb [-y]` receives a YMODEM batch into the current directory. It creates folders and
  writes the exact length from the header. An existing file is refused unless `-y`.
  A name that is absolute or holds `..` is always refused.

A file is written as `<name>.part` in its own folder and renamed after the last block, so a
failed or stopped transfer leaves no half-written file. The line is put in raw mode while the
command runs and restored when it ends. These commands need a serial console (`TTY`): over
telnet they refuse with a message.

```sh
cd /sd
stty 460800
rb -y            # now start the YMODEM send on the PC: sb -k file ...
stty 115200
```

`dbt system deploy` types this itself on a board with a UART console and no USB file
transfer.

See also `stty` and `sha256sum`.
