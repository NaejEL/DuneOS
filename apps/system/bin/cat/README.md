# cat

Prints the contents of one or more files.

## Example

```text
$ cat /sd/notes.txt
buy batteries
call Sam
$ cat a.txt b.txt
```

Several files are printed one after the other. The file is sent out in small
pieces, so a big file does not need free memory.

## Usage

```text
cat [FILE...]
```

With no file name, or with `-` as the name, `cat` copies what it is given on its
input. That is how it is used after a pipe. It has no options.
On a serial console, with no pipe, it waits for what you type until Ctrl-C stops it.

If a file cannot be opened, `cat` prints the reason, carries on with the next one
and ends with status 1.

See also: [head](../head/README.md), [tail](../tail/README.md), [edit](../edit/README.md).
