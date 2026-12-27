# sha256sum

Prints the SHA-256 checksum of each file, so a copy can be compared with its original.

## Example

```text
$ sha256sum /sd/share/wallpaper.dr
6f1e...a9c2  /sd/share/wallpaper.dr
```

Each line is `HASH  NAME`, as GNU `sha256sum` prints it. A file that cannot be read is named on the
error output and the exit status is 1. `dbt` uses it to check what it sent over the serial line.

## Usage

```text
sha256sum [FILE...]
```

Without a file, or for `-`, it reads its input: `cat /init.yaml | sha256sum`.

See also: [rb](../rb/README.md), [rx](../rx/README.md).
