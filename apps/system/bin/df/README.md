# df

Shows how much room each storage has: total, used and free.

## Example

```text
$ df -h
Mounted          Size       Used      Avail
/                1.5M       820K       700K
/sd              14G        2.1G       12G
```

Sizes are in bytes unless you give `-h`. The flash storage is `/` and the SD card
is `/sd`; they only show when the card is in.

## Usage

```text
df [-h] [PATH...]
```

| Option | What it does |
| --- | --- |
| `-h` | Sizes as 1.2K, 4M, 14G |

With a path, only that one is reported; give the storage's own name, such as
`/sd`. A place with no size, such as `/tmp`, is left out of the full list, and
named on its own it is an error (status 1).

See also: [du](../du/README.md), [sd](../sd/README.md).
