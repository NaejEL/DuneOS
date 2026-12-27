# rm

Deletes files, or whole folders with `-r`.

> **Warning:** there is no way back. Deleted files do not go to a bin and cannot
> be recovered.

## Example

```text
$ rm /sd/old.txt
$ rm -r /sd/apps-old
$ rm -f /tmp/maybe.txt
```

## Usage

```text
rm [-rf] FILE...
```

`rm` refuses to remove `/`, and a name that ends in `.` or `..`.

| Option | What it does |
| --- | --- |
| `-r` | Delete a folder and everything in it. Without it, a folder is refused |
| `-f` | Say nothing when a file does not exist or cannot be deleted |

A name that does not exist is an error (status 1) unless you gave `-f`. `rm`
with no name prints its usage; `rm -f` with no name does nothing. There is no
confirmation question. The shell turns `*.txt` into the names that match before `rm`
starts, so list them with [ls](../ls/README.md) first if you are not sure.

See also: [cp](../cp/README.md), [mv](../mv/README.md).
