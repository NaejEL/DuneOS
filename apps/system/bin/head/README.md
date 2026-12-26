# head

Prints the first lines of a file.

## Example

```text
$ head -n 2 /sd/notes.txt
buy batteries
call Sam
```

Without `-n`, `head` prints 10 lines.

## Usage

```text
head [-n N] [FILE...]
```

| Option | What it does |
| --- | --- |
| `-n N` | Print `N` lines instead of 10 (`-n5` and `-5` also work) |

With no file name, `head` reads its input, so it works after a pipe (on a serial console, with no pipe, it waits for what you type until Ctrl-C stops it). With several
files, each one is preceded by a `==> name <==` line. A line longer than 255
characters is cut.

See also: [tail](../tail/README.md), [cat](../cat/README.md).
