# mv

Moves or renames a file or folder.

## Example

```text
$ mv notes.txt old-notes.txt
$ mv a.txt b.txt /sd/archive
```

With two names, the first is renamed to the second. When the last name is an
existing folder, everything before it is moved into that folder.

## Usage

```text
mv SOURCE... TARGET
```

It has no options. More than one source needs a folder as the target, otherwise
`mv` says `target is not a directory`. A failed move prints the reason and ends
with status 1. A name that is already taken is replaced or refused depending on
the storage, so check with [ls](../ls/README.md) first.

A move inside one storage is a rename. `mv` does not copy: to move a file from the
flash to the SD card, [cp](../cp/README.md) it and then [rm](../rm/README.md) the original.
