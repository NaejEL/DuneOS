# ping

Checks that another machine on the network answers, and how fast.

## Example

```text
$ ping 192.168.1.1 2
PING 192.168.1.1 (192.168.1.1): 56 data bytes
64 bytes from 192.168.1.1: icmp_seq=0 ttl=64 time=3.2 ms
64 bytes from 192.168.1.1: icmp_seq=1 ttl=64 time=2.9 ms

--- 192.168.1.1 ping statistics ---
2 packets transmitted, 2 received, 0% packet loss
```

The board must be on a network first: see [`iw`](../iw/README.md) and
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
