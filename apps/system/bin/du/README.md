# du

Shows how much space a folder and everything in it takes.

## Example

```text
$ du -h /sd/apps
3.4M	/sd/apps
```

It prints one line: the total, then the name you gave. Without a name, it measures
the current folder.

## Usage

```text
du [-h] [PATH]
```

| Option | What it does |
| --- | --- |
| `-h` | Show the total as 1.0K, 4M... instead of bytes |

The total is the sum of the file sizes, not the room used on the card, which is
always a bit larger. There is no line per sub-folder. Folders more than 16 levels
down are not counted. A path that does not exist ends with status 1.

See also: [df](../df/README.md), [ls](../ls/README.md).
