# df

Shows how much room each storage has: total, used and free.

## Example

```text
$ df -h
```

It prints one row per storage, with the columns `Filesystem`, `Size`, `Used`, `Available`, `Use%` and
`Mounted on`. The board's own flash is `/`, and the SD card is `/sd`: it only shows when the card is
in.

## Usage

```text
df [-a] [-h] [-k] [PATH...]
```

| Option | What it does |
| --- | --- |
| `-h` | Sizes as 1.2K, 4.0M, 14G |
| `-k` | Sizes in blocks of 1 KiB, the default |
| `-a` | Also list the places that have no size, such as `/tmp` |

With a path, only the storage that holds it is shown: `df /sd/music` shows the card. The first column
is the storage's name, as [`lsblk`](../lsblk/README.md) lists it. A path that does not exist prints an error and ends with
status 1.

See also: [du](../du/README.md), [mount](../mount/README.md).
