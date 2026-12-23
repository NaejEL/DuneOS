# dnsmasq.conf

`dnsmasq` is the DHCP server of an interface that [`/etc/network/interfaces`](interfaces.md) addressed. It follows the Linux dnsmasq's name, its option syntax and its config file, as a documented subset. It never sets an address: it waits for an `inet static` stanza to address the interface, then starts the kernel's DHCP server on it.

```text
dnsmasq [-C <file>] [--test]
```

| Flag | Meaning |
| --- | --- |
| `-C <file>` | read this file instead of the default |
| `--test` | check the file: prints `dnsmasq: syntax check OK.` and exits 0, or prints the error and exits 1. Nothing is started and no address or server is touched. |

Messages go to stderr, as on Linux. Any other flag is refused with exit status 1.

## Where the file is

`/data/dnsmasq/dnsmasq.conf` if it exists, else `/etc/dnsmasq.conf`. The whole file wins: the two are never merged. A `-C` argument wins over both.

`/etc/dnsmasq.conf` is Linux's path, so it breaks the `/etc/<name>/` layout other DuneOS configuration uses; the `/data/dnsmasq/` override is the one you write on the device. Write it with `nano` or `echo >` and `echo >>`:

```text
mkdir /data/dnsmasq
echo interface=ap0 > /data/dnsmasq/dnsmasq.conf
echo listen-address=192.168.5.1 >> /data/dnsmasq/dnsmasq.conf
echo dhcp-range=192.168.5.2,192.168.5.9,255.255.255.0 >> /data/dnsmasq/dnsmasq.conf
echo port=0 >> /data/dnsmasq/dnsmasq.conf
dnsmasq --test
```

## Accepted options

Lines are `key=value`. `#` starts a comment, blank lines are skipped, a trailing CR is stripped.

| Option | Meaning |
| --- | --- |
| `interface=<name>` | The interface to serve. Required, one per file, and not `lo`. |
| `listen-address=<a.b.c.d>` | Optional. It must be an address of that interface, otherwise the daemon reports `error=EADDRNOTAVAIL` and says `listen-address`. |
| `dhcp-range=<start>,<end>[,<netmask>]` | The pool. It must lie inside the interface's subnet, and a netmask must equal the interface's. A lease-time field (`...,12h`) is refused: the kernel's DHCP server has no lease time. |
| `dhcp-option=3[,<addr>]`, `dhcp-option=option:router[,<addr>]` | With an address, the interface is offered as the router (the address must be the interface's own). With no value, no router is offered. With no `dhcp-option` at all the router is offered, as dnsmasq does. |
| `port=0` | No DNS. |

Anything else is refused, and the whole file with it, with one line per refusal:

```text
dnsmasq: unsupported option '<key>' (line <n>)
dnsmasq: invalid value for '<key>' (line <n>)
dnsmasq: missing option 'interface'
```

This covers `dhcp-option=6`, `port=53`, `no-resolv`, `bind-interfaces`, `conf-dir`, a second `interface=`, `interface=lo` and a lease time in `dhcp-range`.

## What it does

It starts when the interface has an address that ifupdown set (`inet static`):

| The interface | State |
| --- | --- |
| not registered yet, or no address | `waiting`: it re-checks every 2 s |
| `inet static` with an address | the kernel DHCP server starts with the pool and the router flag: `applied` |
| addressed by the built-in access-point addressing (an address `ifup` did not set), or a DHCP client | `error=EADDRNOTAVAIL`, with a message saying the interface needs an `inet static` stanza |
| its address changes later | the server stops and the check starts again |

The `RELOAD` verb re-reads the file. An unchanged file touches nothing; a changed one restarts the server. A refused file leaves a running server as it was and reports the error. The `STATUS` verb rewrites the state file.

## State file

`/tmp/state/dnsmasq`, `key=value` lines, rewritten in place:

```text
interface=ap0
address=192.168.5.1
range=192.168.5.2-192.168.5.9
router=yes
state=applied
error=none
```

`state` is `applied`, `waiting` or `error`; `error` is an errno name (`EADDRNOTAVAIL`, `EINVAL`, `ENOENT` for no file) or `none`.

## Deviations from Linux dnsmasq

| What | Linux dnsmasq | DuneOS |
| --- | --- | --- |
| DNS | answers on port 53 | none; `port` absent means no DNS, `port=0` says so, any other value is refused |
| Address | `listen-address` or the interface address, whatever configured it | never sets one; needs an ifupdown `inet static` stanza |
| Lease time | `dhcp-range` carries it | refused; the kernel server has none |
| Leases file | `dnsmasq.leases` | none; `hostapd_cli all_sta` shows the leases of the access point's stations |
| Interfaces | several `interface=` lines | exactly one |
| Control | signals and `dnsmasq.leases` | verbs `RELOAD` and `STATUS`, and the state file |
| `/etc` layout | `/etc/dnsmasq.conf` | the same path, with `/data/dnsmasq/dnsmasq.conf` overriding it |

## Names

| Added | Linux counterpart |
| --- | --- |
| `dnsmasq`, `/etc/dnsmasq.conf` | dnsmasq, DHCP subset |
| `/data/dnsmasq/dnsmasq.conf` | the override for configuration written on the device |
| `/tmp/state/dnsmasq` | no counterpart: DuneOS publishes daemon state as a file, where Linux has a leases file and signals |
