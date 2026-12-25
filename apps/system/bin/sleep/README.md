# sleep

Waits for the time you give, then ends.

## Example

```text
$ sleep 5
$ sleep 1m 30s
$ sleep 0.5
```

These wait 5 seconds, one minute and a half, and half a second.

## Usage

```text
sleep N[smhd]...
```

`s` is seconds (the default), `m` minutes, `h` hours and `d` days. Several times are added up, and a
number may have a decimal part.

Ctrl-C ends it early. A value it cannot read prints the usage line and ends with status 1.

It is mostly used in scripts, see [Shell scripting](../../../../docs/user/shell-scripting.md).
