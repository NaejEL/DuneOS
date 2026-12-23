# ping

Checks that another machine on the network answers, and how fast.

## Example

```text
$ ping 192.168.1.1 2
```

It sends two requests to that address. Each answer prints a line with its size,
its sequence number and the time it took, and a short summary of packets sent
and received ends the run. The board must be on a network first: see [`iw`](../iw/README.md) and
[`ifconfig`](../ifconfig/README.md).

## Usage

```text
ping [-v] <host> [count]
```

| Argument | Meaning |
| --- | --- |
| `host` | An IPv4 address or a name to resolve. |
| `count` | How many requests to send. Default 4. |
| `-v` | Also print the other ICMP packets that arrive while waiting. |

Each request waits 1 second for its answer and prints
`Request timeout for icmp_seq N` if none comes. `ping` returns status 1 when
no reply arrived, when the name cannot be resolved, or on bad usage.
