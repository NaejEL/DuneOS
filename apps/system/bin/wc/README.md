# wc

Counts the lines, words and bytes of a file.

## Example

```text
$ wc /sd/notes.txt
       3      12      70 /sd/notes.txt
$ wc -l /sd/notes.txt
       3 /sd/notes.txt
```

The columns are always in the same order: lines, words, bytes. Each number is
right-aligned in a column of 8, followed by the file name.

## Usage

```text
wc [-lwc] [FILE...]
```

| Option | What it does |
| --- | --- |
| `-l` | Show the lines |
| `-w` | Show the words |
| `-c` | Show the bytes |

Without an option, all three are shown. With several options, only those columns
are shown, still in the order lines, words, bytes. A word is a run of characters
with no space, tab or line break. With several files, each gets its own line;
there is no total. With no file, `wc` reads its input and prints no name.

See also: [grep](../grep/README.md), [cat](../cat/README.md).
