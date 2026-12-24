# grep

Prints the lines of a file that match a pattern.

## Example

```text
$ grep -n wifi /sd/notes.txt
3:wifi password is on the router
7:check wifi again
$ grep -c wifi a.txt b.txt
a.txt:2
b.txt:0
```

With more than one file, each line starts with the file name.

## Usage

```text
grep [-vnci] PATTERN [FILE...]
```

| Option | What it does |
| --- | --- |
| `-i` | Ignore upper and lower case |
| `-n` | Put the line number in front of each line |
| `-c` | Print only how many lines match |
| `-v` | Print the lines that do not match |

With no file, `grep` reads its input, so it works after a pipe.

The pattern is a small regular expression: `.` any character, `^` and `$` for
the start and end of a line, `*` `+` `?` to repeat, `[abc]` `[^abc]` `[a-z]` for
sets, and `\d` `\w` `\s` for digit, word character and space. Groups `( )`,
`|` and back-references are not supported. The pattern can be 127 characters
long; a line longer than 255 characters is cut.

## Exit status

`0` when at least one line matched, `1` when none did, and `2` when something
was wrong: an unknown option, a missing pattern, a bad pattern or a file that
cannot be opened.

See also: [sed](../sed/README.md), [find](../find/README.md), [wc](../wc/README.md).
