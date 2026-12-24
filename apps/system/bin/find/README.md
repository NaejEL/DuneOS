# find

Searches a folder and everything below it for files and folders, by name or kind.

## Example

```text
$ find /sd -name '*.txt'
/sd/notes.txt
/sd/projects/todo.txt
$ find /sd -type d
/sd
/sd/apps
/sd/projects
```

Each match is printed with its full path, one per line.

## Usage

```text
find [FOLDER] [-name PATTERN] [-type f|d]
```

| Option | What it does |
| --- | --- |
| `-name PATTERN` | Keep names that match the pattern: `*` is any text, `?` one character, `[abc]` one of those characters. Only the name is compared, not the folder |
| `-type f` | Only files |
| `-type d` | Only folders |

Without a folder, `find` starts at the current folder. The starting folder is
printed too when it matches. Put the pattern in quotes so the shell leaves the
`*` alone. Folders more than 24 levels down are not searched. An unknown option, or
a start folder that does not exist, ends with status 1.

See also: [ls](../ls/README.md), [grep](../grep/README.md).
