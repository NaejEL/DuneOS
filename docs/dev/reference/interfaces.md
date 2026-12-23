# interfaces, ifup, ifdown and networking

DuneOS addresses its network interfaces from the same file Debian's ifupdown reads,
`/etc/network/interfaces`, with the `ifup` and `ifdown` commands and a `networking`
service. It is a documented subset of ifupdown: anything outside it is refused by name.

The file, the commands and the service are policy over the kernel's interface registry
(`wlan0`, `ap0`, `lo`, and `eth0` where a board has one) and its `SIOC*` requests, which
need the `NET_ADMIN` permission. The kernel keeps the mechanism; nothing here is built in.

## Where the file is

| Path | Role |
| --- | --- |
| `/data/network/interfaces` | Your file. When it exists it is the whole configuration. |
| `/etc/network/interfaces` | The image's file. Read only when `/data/network/interfaces` does not exist. |
| `ifup -i <file>` | Another file, for that one command. It wins over both. |

The file that wins is read whole: nothing is merged with the other one. No image ships
either file, so an interface is only configured after you write one. On the device:

```sh
mkdir /data/network
echo allow-hotplug ap0 > /data/network/interfaces
echo iface ap0 inet static >> /data/network/interfaces
echo address 192.168.5.1/24 >> /data/network/interfaces
```

or use `nano /data/network/interfaces`.

## Accepted stanzas and options

| Line | Meaning |
| --- | --- |
| `auto <if>...` | `ifup -a` and the `networking` service configure these. |
| `allow-hotplug <if>...` | The `networking` service configures these when the interface appears. `ifup -a` does not. |
| `iface <if> inet static` | A fixed address. |
| `iface <if> inet dhcp` | The kernel's DHCP client. |
| `iface <if> inet manual` | Brings the interface up and sets nothing else. |
| `iface lo inet loopback` | Accepted and does nothing: `lo` belongs to the network stack. |
| `address <a.b.c.d>[/<prefix>]` | `static` only. |
| `netmask <a.b.c.d>` | `static` only. With a `/prefix` on `address` the two must agree, otherwise the stanza is refused. Without either, the mask is 255.255.255.0. |
| `gateway <a.b.c.d>` | `static` or `dhcp`. Installed as the administrator's default route. |
| `metric <n>` | `static` or `dhcp`. The interface metric: the default route is the usable interface with the lowest metric. |
| `source <path>` | A literal path, one level deep. A glob (`*`, `?`, `[`) or a `source` inside a sourced file is refused. |
| `# ...` | Comment. Blank lines are skipped. |

Everything else is refused with

```
ifup: unsupported option '<word>' (line <n>)
```

or, for a known option with a bad value, `ifup: invalid value for '<word>' (line <n>)`.
The refused stanza is skipped; the other stanzas still apply, and the command exits 1.
Refused: `inet6`, `inet ppp`, `bootp` and `tunnel`, the hooks `pre-up`, `up`, `post-up`,
`down` and `post-down`, `dns-nameservers`, `hwaddress`, `wpa-*`, `mapping`, `allow-<other>`
and `source-directory`.

A complete example, WiFi station plus an access point with its own subnet:

```
auto lo
iface lo inet loopback

allow-hotplug wlan0
iface wlan0 inet dhcp
    metric 600

allow-hotplug ap0
iface ap0 inet static
    address 192.168.5.1/24
```

## ifup and ifdown

```
ifup   [-a] [-n] [-v] [-f] [-i <file>] [<interface>...]
ifdown [-a] [-n] [-v] [-f] [-i <file>] [<interface>...]
```

| Flag | Effect |
| --- | --- |
| `-a` | Every interface marked `auto` (`ifdown -a` goes in reverse order). |
| `-n` | Print the actions and issue nothing. |
| `-v` | Print each action as it is done. |
| `-f` | Act even when `/tmp/state/ifstate` says the interface is already in that state. |
| `-i <file>` | Read another interfaces file. |

Any other flag is refused. Single-letter flags can be combined (`-nav`).

- **static** sets the address, the netmask and the `static` method, then the metric and
  the gateway. With `-f` it first stops a DHCP server that runs on the interface, because
  the address cannot change under one.
- **dhcp** sets the `dhcp` method and the metric. A `gateway` on a `dhcp` stanza is
  reported if the kernel cannot take it (a lease has no address yet).
- **manual** sets `IFF_UP` and nothing else.
- **ifdown** clears `IFF_UP`. The kernel keeps the address, method and metric for the
  boot, so a later `ifup` restores the link.
- An interface that is not registered prints `ifup: interface <if> not found` and gives
  exit status 1 for it; the others are still processed.
- A second `ifup` of an interface already configured prints `ifup: interface <if> already
  configured` and issues nothing. `ifdown` of an interface that is not configured prints
  `ifdown: interface <if> not configured`.
- A refusal by the kernel (for example `EPERM` without `NET_ADMIN`) is reported for that
  interface only: `ifup: <if>: set address failed: Operation not permitted`.

`/tmp/state/ifstate` holds one `<if>=<if>` line per configured interface, as Debian's
`/run/network/ifstate` does. It is on `/tmp`, so it is empty after a reboot.

Exit status: 0 on success, 1 when an interface failed, was not found, a line was refused
or the command line is wrong. Messages go to stderr; the `-n` and `-v` action lines go to stdout.

### wlan0

The `wifi_daemon` keeps the association; `inet dhcp` is the kernel's DHCP client running
on the carrier the daemon brings, and `inet static` gives a static address on that carrier.
`ifdown wlan0` clears `IFF_UP`, so the daemon publishes the link down and stops
reconnecting. `ifup wlan0` sets it up again; reconnecting is `wpa_cli reconnect`.

### ap0

`inet static` addresses `ap0` for `hostapd` and `dnsmasq`. See [hostapd.conf](hostapd-conf.md)
and [dnsmasq.conf](dnsmasq-conf.md).

### eth0

The same rules. The stanza is accepted and waits for the interface to be registered.

## The networking service

`networking` is Debian's `networking.service` (`ifup -a`) merged with udev's `allow-hotplug`
handling, because DuneOS has no udev and `init.yaml` cannot pass `-a`.

1. It reads the file. With no file it exits at once.
2. It applies each `auto` and `allow-hotplug` stanza as soon as its interface is
   registered, polling the registry every 2 seconds.
3. It exits when every listed interface has been applied. The kernel keeps the
   configuration across a link loss or a detach for the rest of the boot.
4. The verb `RELOAD` (sent with `duneos_send`) re-reads the file and applies again the
   stanzas that changed.

It is not started by default. An image that wants it lists it in `init.yaml`:

```yaml
- path: /bin/networking.dap
  restart: no
```

## Names with no exact Linux counterpart

| DuneOS | Linux | Reason |
| --- | --- | --- |
| `/etc/network/interfaces`, `ifup`, `ifdown` | Debian ifupdown, BusyBox | A subset; the rest is refused by name. |
| `/data/network/interfaces` | none | `/data` is the writable internal storage and overrides `/etc`. |
| `networking` service | `networking.service` and udev | One service does both, see above. |
| `/tmp/state/ifstate` | `/run/network/ifstate` | Same line format. DuneOS has no `/run`. |
| `ifup wlan0` does not associate | `wpa-conf` in the stanza | `wpa-*` is refused; reconnecting is `wpa_cli reconnect`. |
| `lo` stanza is a no-op | `lo` is created by ifup | `lo` belongs to the network stack. |
