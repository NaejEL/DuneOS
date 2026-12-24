# start-stop-daemon

Starts a program that keeps running after you leave the shell.

## Example

```text
$ start-stop-daemon -S -b -x /bin/telnetd -- -p 2323
```

`telnetd` starts with the arguments that follow `--`. A program started with `&` ends when its shell
ends; this one does not.

## Usage

```text
start-stop-daemon -S -b -x PROGRAM [-- ARGUMENTS...]
```

| Option | What it does |
| --- | --- |
| `-S` | Start the program |
| `-b` | In the background. Required with `-S` |
| `-x PROGRAM` | The program, as a path or as a name found on `$PATH`. The `.dap` ending is optional |

What the program prints goes nowhere, and it runs until it ends, you stop it with
[`killall`](../killall/README.md), or the board restarts. To have a program at every start, list it in
[`init.yaml`](../../../../docs/dev/dbt/system-images.md) instead.

If a program of the same name already runs, it prints `PROGRAM is already running` and its process
number, and starts nothing. The other options of Linux, `-K` (stop) included, are refused by name.
Every failure ends with status 1.

It is not in every image. When the shell does not find it, copy it to `/sd/bin`
([Running apps](../../../../docs/user/running-apps.md#add-an-app)).
