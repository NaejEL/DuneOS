# ls

Lists the files and folders in a folder, one per line.

## Example

```text
$ ls /sd
apps
bin
notes.txt
$ ls -l /sd/notes.txt
-rw-r--r--  1 root     root         1234 Dec 23 10:05 /sd/notes.txt
```

## Usage

```text
ls [-1alhpF] [PATH...]
```

| Option | What it does |
| --- | --- |
| `-l` | Long format: the kind and rights, the owner, the size in bytes, the date (UTC) and the name. `d` at the start of the line is a folder |
| `-h` | With `-l`, sizes as 1.2K, 5.0M |
| `-a` | Also show hidden files (names that start with a dot) |
| `-p` | Put a `/` after the name of a folder |
| `-F` | The same, and a `*` after a file that can be executed |
| `-1` | One name per line, which is always the case |

Options can be joined (`ls -la`). Without a path, `ls` lists the current folder. Give several paths and
each folder is listed under its own `name:` heading.

`ls /` lists the board's own flash and every place mounted on it, such as `sd`, `tmp`, `dev` and `proc`.
The owner is always `root`: the board has no users.

If a path cannot be read, `ls` prints the reason and ends with status 1.

See also: [cat](../cat/README.md), [find](../find/README.md), [du](../du/README.md).
