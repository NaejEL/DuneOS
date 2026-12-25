# services

Lists the services and apps of the board, running or stopped, and what happens when they end.

## Example

```text
$ services
```

It prints a table with one line per service:

| Column | Meaning |
| --- | --- |
| `NAME` | The name to give to [`stop`](../stop/README.md), [`start`](../start/README.md) and [`restart`](../restart/README.md) |
| `STATE` | `active`, or `stopped` when you stopped it with `stop` |
| `POLICY` | What the system does when it ends: `always` starts it again, `on-failure` only after an error, `no` leaves it |
| `RESTARTS` | How many times it was started again since the board started |

## Usage

```text
services
```

It takes no argument and shows at most 16 lines.

The services started with the board are listed in its `init.yaml`, see
[System images and profiles](../../../../docs/dev/dbt/system-images.md). To see only what is running, use
[`ps`](../ps/README.md).
