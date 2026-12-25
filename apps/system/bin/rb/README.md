# rb

Receives a YMODEM batch on the shell's serial console into the current folder, as `lrzsz`'s `rb` does.

## Example

```text
$ cd /sd
$ stty 460800
$ rb -y
```

Then start the send on the PC (`sb -k file ...`), and give the line back with `stty 115200`.
`dbt system deploy` types this itself on a board with a UART console and no USB file transfer.

`rb` creates the folders of the names it receives and writes the exact length from each header. An
existing file is refused unless `-y`; a name that is absolute or holds `..` is always refused. Each
file is written as `<name>.part` and renamed after its last block, so a failed or stopped transfer
leaves no half-written file. The line is raw while the command runs and restored when it ends.
Over telnet there is no serial console and `rb` refuses with a message.

If the command is killed from outside (a forced stop of the process, not Ctrl-C), the file being
received stays as `<name>.part`; the line is given back by the shell. A transfer never truncates
an existing `<name>.part`: it refuses with a message, so remove a leftover one first (`dbt system deploy`
removes the `.part` of a file it sends again). If the final rename fails after the old file was
removed, the received data stays in `<name>.part` and the message says so.

## Usage

```text
rb [-y]
```

See also: [rx](../rx/README.md), [stty](../stty/README.md), [sha256sum](../sha256sum/README.md).
