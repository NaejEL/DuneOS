# ping

Checks that another machine on the network answers, and how fast.

## Example

```text
$ ping -c 4 example.org
PING example.org (93.184.216.34): 56 data bytes
64 bytes from 93.184.216.34: seq=0 ttl=57 time=12.345 ms
```

It sends four requests, one line per answer, then prints how many came back and the shortest, average
and longest time. A request with no answer prints no line. The board must be on a network first: see
[`wpa_cli`](../wpa_cli/README.md) or the [wifi](../../../user/wifi/README.md) app.

## Usage

```text
ping [-c COUNT] [-W SECONDS] [-q] [-v] HOST
```

| Option | What it does |
| --- | --- |
| `-c COUNT` | Stop after this many requests. Without it, `ping` runs until you press Ctrl-C (it then still prints its statistics) |
| `-W SECONDS` | How long to wait for each answer: 1 to 60, 1 by default |
| `-q` | Only the summary |
| `-v` | Also show the other network control messages that arrive meanwhile |

`HOST` is a name or an address. `ping: bad address 'NAME'` means the name is unknown, or the board has
no network.

The status is 0 when at least one answer came, and 1 otherwise.
