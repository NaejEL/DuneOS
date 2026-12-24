# free

Shows how much memory the board has left.

## Example

```text
$ free
              total        used        free      shared  buff/cache   available
Mem:            300         200         100           0           0         100
Swap:             0           0           0
```

The numbers are in KiB. Read the `free` column. On a board with external memory (PSRAM), `Mem:` counts
both memories together.

## Usage

```text
free [-b | -k | -m | -h]
```

| Option | What it does |
| --- | --- |
| `-b` | Bytes |
| `-k` | KiB, the default |
| `-m` | MiB |
| `-h` | The unit that fits best, as in `100Ki` |

`shared`, `buff/cache` and `Swap:` are always 0: the board has none of them.

## The details

An app also needs its memory in one piece, so it can fail to start while `free` still shows room.
`cat /proc/meminfo` has the rest of the picture:

| Line | Meaning |
| --- | --- |
| `MemFree`, `MemTotal` | The board's own memory |
| `MemLargest` | The biggest single block that is free |
| `ExtFree`, `ExtTotal` | External memory, on boards that have it |
| `ExecPoolSize` and the lines beside it | The room reserved for the code of running apps |

See also [`ps`](../ps/README.md), which lists what is running.
