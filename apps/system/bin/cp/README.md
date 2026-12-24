# cp

Copies files, or whole folders with `-r`.

## Example

```text
$ cp notes.txt /sd/backup.txt
$ cp -r /sd/apps /sd/apps-old
$ cp a.txt b.txt /sd/archive
```

When the last name is a folder, each file is copied into it under its own name.
Otherwise there must be exactly one source, copied to the new name. An existing
target file is overwritten without asking.

## Usage

```text
cp [-r] SOURCE... TARGET
```

| Option | What it does |
| --- | --- |
| `-r` | Copy folders and everything in them |

Without `-r`, a folder is skipped with a message and `cp` ends with status 1. A
folder tree deeper than 16 levels is refused. Any other failure (a file that does
not exist, a full card) prints the reason and ends with status 1.

See also: [mv](../mv/README.md), [rm](../rm/README.md).
