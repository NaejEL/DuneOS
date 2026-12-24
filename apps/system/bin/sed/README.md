# sed

Replaces, deletes or picks out lines of text with a pattern.

## Example

```text
$ sed 's/cat/dog/g' pets.txt
the dog sat
my dog and your dog
$ sed '/^#/d' config.txt
```

The result is printed; the file itself is not changed. To keep it, redirect it to
another file with the shell.

## Usage

```text
sed [-n] 's/OLD/NEW/[g][p]' [FILE...]
sed [-n] '/PATTERN/d' [FILE...]
sed [-n] '/PATTERN/p' [FILE...]
```

| Command | What it does |
| --- | --- |
| `s/OLD/NEW/` | Replace the first match on each line. Add `g` for every match, `p` to print a changed line again |
| `/PATTERN/d` | Delete the lines that match |
| `/PATTERN/p` | Print the lines that match (twice, unless `-n`) |
| `-n` | Print only what `p` asks for |

In `NEW`, `&` stands for the text that matched, and `\&` is a real `&`. After
`s` you can use another character than `/` if it is easier (`s|a/b|c|`). The
pattern follows the same small syntax as [grep](../grep/README.md). There are no
line ranges and no other commands. With no file, `sed` reads its input. Lines
longer than 255 characters are cut. A bad script ends with status 1.
