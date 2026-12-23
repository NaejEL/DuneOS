# bqprov

Writes the board's battery capacity into the BQ27220 fuel gauge, so that the charge percentage is right.

> **Warning:** This command **writes to the gauge chip**. It changes the capacity the gauge uses to work out the charge percentage. The setting is kept in the chip's RAM, so it is lost when the gauge loses power (for example when you disconnect the battery), and the battery service sets it again at start-up. A wrong value gives a wrong percentage until you disconnect the battery. Run it only when you mean to.

## Example

```text
$ bqprov
```

It prints the voltage and percentage before and after, between `--- bqprov begin ---` and `--- bqprov end ---`. The last line before the end says what happened: `already matched the board, nothing written` when the gauge was right, or `OK reconfigured` when it was set differently.

## What it does

The battery service (`battery_daemon`) does the same thing once when it starts. `bqprov` does it now, and prints the result on your console. Use it when a gauge was just reconnected, or when the service is not running.

The value comes from the board's description, not from anything you type. The command takes no arguments.

## Result

| Last line | Meaning |
| --- | --- |
| `already matched the board, nothing written` | The gauge was right. Exit status 0. |
| `OK reconfigured` | The gauge was changed. Exit status 0. |
| `FAIL <number>` | The write failed. Run [`bqinfo`](../bqinfo/README.md) and read its `OperationStatus` line. Exit status 4. |
| `FATAL cannot open the gauge` | The board has no gauge that answers. Exit status 2. |

Run `bqinfo` afterwards to check the result in full.
