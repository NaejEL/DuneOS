# tail

Prints the last lines of a file, or keeps showing new lines as they are added.

## Example

```text
$ tail -n 3 /sd/notes.txt
call Sam
pay rent
water plants
$ tail -f /tmp/app.log
[following -- Ctrl-C to stop]
```

Without `-n`, `tail` prints 10 lines.

## Usage

```text
tail [-n N] [-f] FILE
```

| Option | What it does |
| --- | --- |
| `-n N` | Print `N` lines instead of 10. The most it keeps is 32 |
| `-f` | Follow the file: print what is added to it from now on, until you press Ctrl-C |

`tail` needs a file name; it does not read a pipe. A line longer than 127
characters is cut.

`-f` does not show the old last lines first: it starts at the end of the file and
shows only what is written after that. It checks the file ten times a second.
Press **Ctrl-C** to stop; you are back at the prompt.

See also: [head](../head/README.md), [cat](../cat/README.md), [logs](../logs/README.md).
