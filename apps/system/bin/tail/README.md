# tail

Prints the last lines of a file, or keeps showing new lines as they are added.

## Example

```text
$ tail -n 3 /sd/notes.txt
call Sam
pay rent
water plants
$ tail -f /sd/var/log/messages
$ dmesg | tail -n 5
```

Without `-n`, `tail` prints 10 lines.

## Usage

```text
tail [-n N] [-f] [FILE]
```

| Option | What it does |
| --- | --- |
| `-n N` | Print `N` lines instead of 10. `-N` works too, as in `tail -5` |
| `-f` | Then keep showing what is added to the file, until you press Ctrl-C |

It reads one file: names after the first are ignored. Without a file, or with `-`, it reads its input,
so it works after a pipe. There it keeps at most 32 lines, cuts a line at 127 characters, and `-f` is
refused.

An error prints the reason and ends with status 1.

See also: [head](../head/README.md), [cat](../cat/README.md), [logread](../logread/README.md).
