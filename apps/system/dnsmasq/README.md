# dnsmasq

Gives an address to each device that joins a network of the board (a DHCP server).

You only need it when you chose the addresses of the network yourself. Otherwise
[hostapd](../hostapd/README.md) already does it, with `192.168.4.2` to `192.168.4.9`.

## Example

First give `ap0` its address, as in [networking](../networking/README.md). Then:

```text
$ mkdir /data/dnsmasq
$ echo interface=ap0 > /data/dnsmasq/dnsmasq.conf
$ echo dhcp-range=192.168.5.2,192.168.5.9,255.255.255.0 >> /data/dnsmasq/dnsmasq.conf
$ echo port=0 >> /data/dnsmasq/dnsmasq.conf
$ dnsmasq --test
dnsmasq: syntax check OK.
$ dnsmasq > /dev/null 2>&1 &
```

`cat /run/dnsmasq` tells you if it works: `state=applied`.

## Usage

```text
dnsmasq [-C FILE] [--test]
```

| Option | What it does |
| --- | --- |
| `-C FILE` | Read this file instead of the usual one |
| `--test` | Check the file, then end: status 0 when it is right, 1 with the error otherwise |

Nothing starts it at boot: start it by hand, or from an `init.yaml` of your own. After a change of the file,
type `killall dnsmasq` and start it again.

## The configuration file

`/data/dnsmasq/dnsmasq.conf` when it exists, else `/etc/dnsmasq.conf`. Lines are `key=value` and `#` starts a
comment.

| Line | Meaning |
| --- | --- |
| `interface=NAME` | The interface to serve. Required, one per file, and not `lo` |
| `listen-address=A.B.C.D` | Optional. It must be the address of that interface |
| `dhcp-range=FIRST,LAST[,NETMASK]` | The addresses to give. They must be in the network of the interface. A lease time (`,12h`) is refused |
| `dhcp-option=3[,ADDRESS]` | Whether the board offers itself as the router: with its own address, or no address for no router. Without this line it does, as on Linux. `option:router` is the same as `3` |
| `port=0` | No DNS server, which is always the case |

Any other line refuses the whole file, by name and line number:
`dnsmasq: unsupported option 'KEY' (line N)`.

## The state

`/run/dnsmasq` holds the interface, the addresses, `state` and `error`.

| `state` | Meaning |
| --- | --- |
| `waiting` | The interface has no address yet. It looks again every 2 seconds |
| `applied` | Devices get their address |
| `error` | `EADDRNOTAVAIL`: the interface has no fixed address from the `interfaces` file. `EINVAL`: a line is wrong, or the range is outside the network. `ENOENT`: there is no file |

## Differences from Linux

- No DNS: only the DHCP server.
- It never uses an address it did not find in the `interfaces` file, so an `ap0` that still has its built-in
  address is refused.
- One interface per file, no lease time and no lease file.
  [`hostapd_cli all_sta`](../bin/hostapd_cli/README.md) shows who got which address.
- No signal makes it read its file again. An app can send it the message `RELOAD` or `STATUS` with
  `duneos_send`.
