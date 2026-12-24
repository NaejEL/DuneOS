# rx

Receives one file over XMODEM on the shell's serial console, as BusyBox's `rx` does.

## Example

```text
$ rx /sd/notes.txt
```

Then start the XMODEM send on the PC (for example `sx -k notes.txt`). The file is written as
`notes.txt.part` and renamed after the last block, so a failed or stopped transfer leaves no
half-written file. Exit status 0 on success, 1 on failure.

XMODEM has no length: three or more `0x1A` bytes at the end of the last block are removed (the
BusyBox rule), so a file that really ends in one or two `0x1A` bytes keeps them, and a file that
ends in three or more loses them. Use [rb](../rb/README.md) when the exact length matters.

The line is put in raw mode while the command runs and restored when it ends. The command needs a
serial console (`TTY`); over telnet it refuses with a message.

If the command is killed from outside (a forced stop of the process, not Ctrl-C), the file being
received stays as `<name>.part`; the line is given back by the shell. A transfer never truncates
an existing `<name>.part`: it refuses with a message, so remove a leftover one first (`dbt system deploy`
removes the `.part` of a file it sends again). If the final rename fails after the old file was
removed, the received data stays in `<name>.part` and the message says so.

## Usage

```text
rx FILE
```

See also: [rb](../rb/README.md), [stty](../stty/README.md), [sha256sum](../sha256sum/README.md).
