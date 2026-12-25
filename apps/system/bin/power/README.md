# power

Puts the board into deep sleep, shows what keeps it awake, or keeps it awake on purpose.

## Example

```text
$ power status
$ power sleep -t 120
$ power hold display &
```

The second line puts the board to sleep and wakes it again after 120 seconds. See
[Sleeping the board](../../../../docs/user/sleep.md) for what sleep does and which
button wakes each board.

## Usage

```text
power status | sleep [-f] [-t SECONDS] | hold cpu|display
```

| Command | What it does |
| --- | --- |
| `power status` | Prints the lock counts and who holds them, the wake button, and whether this start followed a deep sleep |
| `power sleep` | Unmounts the SD card, turns the board almost completely off, and starts it again when the wake button is pressed |
| `power sleep -t SECONDS` | Also wakes the board by itself after that time, up to 24 hours |
| `power sleep -f` | Sleeps although a program holds a CPU lock, or the SD card cannot be unmounted |
| `power hold cpu` | Blocks sleep until the command is stopped |
| `power hold display` | Keeps the screen on until the command is stopped |

`power hold` runs until you press Ctrl-C. With `&`, `killall power` lets it go.

Waking up is a restart: the board boots again and the programs that were running are gone.
Sleep is refused with a line that says why when audio or a USB transfer is running, the wake
button is held, or the SD card is in use; `-f` overrides the first and the last, never a held
wake button.

A board with no wake button cannot deep-sleep and does not carry the command. The command
needs the `power` permission.

Linux has no command with this name: `systemctl suspend` and `rtcwake` are the closest, and
there is no systemd here.
