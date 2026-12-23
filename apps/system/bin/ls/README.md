# ls

Lists the files and folders in a folder, one per line.

## Example

```text
$ ls /sd
apps/
bin/
notes.txt
$ ls -lh /sd
d        0  apps/
d        0  bin/
-     1.2K  notes.txt
```

A folder name ends with `/`. Without a folder name, `ls` lists the current folder.

## Usage

```text
ls [-lah] [PATH...]
```

| Option | What it does |
| --- | --- |
| `-l` | Long format: `d` for a folder or `-` for a file, then the size in bytes, then the name |
| `-a` | Also show hidden files (names that start with a dot) |
| `-h` | Show sizes as 1.2K, 4M... instead of bytes (with `-l`) |

You can combine them (`ls -la`). Give several paths and each folder is listed
under its own `name:` heading. A file given as a path prints its own line.

`ls /` lists the root of the board's flash storage plus the mounted places such as
`sd`, `tmp` and `dev`.

If a path cannot be read, `ls` prints the reason and ends with status 1.

See also: [cat](../cat/README.md), [find](../find/README.md), [du](../du/README.md).
