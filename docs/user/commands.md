# Commands

Everything you can type in [the shell](shell.md), one line each. `[ ]` marks what is
optional. Commands with a link have their own page.

Not every board has every command. `ls /bin` shows the ones you have.

## Files

| Command | What it does |
| --- | --- |
| `ls [-lah] [PATH]` | List a folder. `-l` adds details, `-a` shows hidden files, `-h` shows readable sizes |
| `cd FOLDER` | Go to a folder |
| `pwd` | Show the current folder |
| `cat FILE` | Show a file |
| `head [-n N] FILE` | Show the first lines |
| `tail [-n N] [-f] FILE` | Show the last lines. `-f` keeps showing new ones |
| `edit FILE` | Open the [text editor](editing-text.md) |
| `cp [-r] FROM TO` | Copy. `-r` copies a whole folder |
| `mv FROM TO` | Move or rename |
| `rm [-rf] FILE` | Delete, with no way back. `-r` deletes a whole folder |
| `mkdir [-p] FOLDER` | Create a folder |
| `touch FILE` | Create an empty file |
| `find FOLDER -name '*.txt'` | Search for files by name |
| `df [-h]` | Show the free space of each storage |
| `du [-h] [PATH]` | Show how much space a folder takes |

## Text

| Command | What it does |
| --- | --- |
| `grep [-vnci] TEXT [FILE]` | Show the lines that contain a text. `-i` ignores case, `-n` adds line numbers, `-c` counts, `-v` shows the other lines |
| `wc [-lwc] [FILE]` | Count lines, words and bytes |
| `sed 's/OLD/NEW/g' [FILE]` | Replace text |
| `echo TEXT` | Print a text |

## Apps

| Command | What it does |
| --- | --- |
| `NAME` | Start an app and wait for it to end |
| `run -b NAME` | Start an app in the background |
| `ps` | List what is running, with the memory used |
| `kill NAME`, `stop NAME` | Stop an app |
| `services` | List the apps that start with the board |
| `start NAME` | Start a stopped service |
| `restart NAME` | Restart a service |

A service you stop stays stopped until you `start` it or restart the board.

## Network

| Command | What it does |
| --- | --- |
| `iw scan` | List the WiFi networks around you |
| `iw join NAME [PASSWORD]` | Join a network and remember it |
| `iw join --temp NAME` | Join an open network without remembering it |
| `iw status` | Show the current connection |
| `iw disconnect` | Leave the network |
| `iw reconnect` | Join it again |
| `ifconfig` | Show the addresses of the board |
| `ifconfig wlan0 down` | Turn WiFi off. `up` turns it back on |
| `ping HOST` | Check that a machine answers |

## The board

| Command | What it does |
| --- | --- |
| `free` | Show the free memory |
| `battery` | Show the battery level |
| `klog` | Show the system log |
| `logs [APP]` | Show the log of an app |
| `reboot` | Restart the board |
| `reboot download` | Restart ready for [flashing](flashing.md) |
| `shot NAME` | Save a picture of the screen. See [Screenshots](../dev/screenshots.md) |

`klog` keeps the latest messages only. On the CardPuter and the T-Embed they survive a
restart, which helps to find out why the board restarted.

## SD card

| Command | What it does |
| --- | --- |
| `sd info` | Show the card, its size and its free space |
| `sd eject` | Make the card safe to take out |
| `sd remount` | Use the card again after putting it back |
| `sd check` | Check that the card can be read |
| `sd format --yes` | **Erase everything** and format the card |

More in [The SD card](sd-card.md).

## Electronics

| Command | What it does |
| --- | --- |
| [`gpio`](commands/gpio.md) | Read and set the pins |
| [`i2c`](commands/i2c.md) | Find and talk to I2C devices |
| `input` | Show the buttons and keys as you press them |

## Special tools

| Command | What it does |
| --- | --- |
| `sh FILE` | Run a [script](shell-scripting.md) |
| `usbmode jtag`, `usbmode otg` | Choose what the USB port does |
| `fwupd list` | List the [companion chips](companion-firmware.md) that can be updated |
