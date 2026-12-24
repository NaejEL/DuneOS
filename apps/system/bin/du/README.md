# du

Shows how much space a folder and everything in it takes.

## Example

```text
$ du a
2	a/b
1	a/c
5	a
$ du -sh /sd/apps
```

Each folder has its line, with its size in KiB, and the last line is the total. `-s` keeps only the
total.

## Usage

```text
du [-s] [-h] [-k] [PATH...]
```

| Option | What it does |
| --- | --- |
| `-s` | Only the total of each path |
| `-h` | Sizes as 1.0K, 4.0M |
| `-k` | Sizes in KiB, the default |

Without a path, it measures the current folder.

Each file counts for its size, rounded up to 1 KiB. The room really used on the card is a bit larger. A
path that does not exist prints an error and ends with status 1.

See also: [df](../df/README.md), [ls](../ls/README.md).
