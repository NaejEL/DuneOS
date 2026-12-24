# sh

Runs a shell script from a file, or a piece of shell text given on the command line.

## Example

```text
$ cat /sd/hello.sh
echo "hello $1"
$ sh /sd/hello.sh world
hello world
$ sh -c "echo one; echo two"
one
two
```

Words after the file name become `$1`, `$2` and so on inside the script.

## Usage

```text
sh FILE [ARGS]
sh -c TEXT
```

| Form | What it does |
| --- | --- |
| `sh FILE [ARGS]` | Runs the script in `FILE`, with `ARGS` as its arguments. |
| `sh -c TEXT` | Runs `TEXT` as if you had typed it. |

Without arguments, or with another option, `sh` prints its usage and returns
status 2. Otherwise the status is that of the last command in the script.

You rarely need to type `sh` yourself: the shell calls it for you when a
line needs loops, conditions, functions or `$(...)`. The language is
described in [Shell scripting](../../../../docs/user/shell-scripting.md).

Boards without external memory (PSRAM), such as the CardPuter, have no `sh`: their
shell runs scripts itself. Type the name of the script there.
