# start

Starts again a service that you stopped with `stop`.

## Example

```text
$ stop syslogd
stop: 'syslogd' stopped
$ start syslogd
start: 'syslogd' started
```

## Usage

```text
start NAME
```

It only knows the services that [`stop`](../stop/README.md) stopped since the board started; they are the
`stopped` ones in the list of [`services`](../services/README.md). To start any other program, type its
name, with `&` to keep the prompt ([The shell](../../../../docs/user/shell.md)).

Exactly one name is accepted. Errors end with status 1:

| Message | Meaning |
| --- | --- |
| `'NAME' not found or not stopped` | `stop` did not stop it |
| `'NAME' is already running` | Nothing to do. Just after a `stop`, wait a second and try again |
| `'NAME' out of memory` | Stop another app first |
