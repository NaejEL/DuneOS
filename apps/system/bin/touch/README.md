# touch

Creates an empty file if it does not exist yet.

## Example

```text
$ touch /sd/todo.txt
$ ls /sd
todo.txt
```

## Usage

```text
touch FILE...
```

It has no options. A file that already exists is left as it is, its date
included. A failure prints
the reason and ends with status 1.

See also: [mkdir](../mkdir/README.md), [edit](../edit/README.md).
