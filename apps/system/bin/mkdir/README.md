# mkdir

Creates a folder.

## Example

```text
$ mkdir /sd/projects
$ mkdir -p /sd/projects/robot/logs
```

## Usage

```text
mkdir [-p] FOLDER...
```

| Option | What it does |
| --- | --- |
| `-p` | Create the missing folders on the way, and do not complain if it already exists |

Without `-p`, the folder above the new one must already exist, and a name that is
taken is an error. A failure prints the reason and ends with status 1.

See also: [touch](../touch/README.md), [rm](../rm/README.md).
