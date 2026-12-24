# networking

Gives each network interface the address you wrote in the `interfaces` file, when the board starts.

## Example

Give the board's own network a fixed address, for good:

```text
$ mkdir /data/network
$ echo allow-hotplug ap0 > /data/network/interfaces
$ echo iface ap0 inet static >> /data/network/interfaces
$ echo address 192.168.5.1/24 >> /data/network/interfaces
$ reboot
```

You can also write the file with `edit /data/network/interfaces`. To apply it now, without a restart, use
[`ifup ap0`](../bin/ifup/README.md).

You do not need this file to use WiFi: without it, `wlan0` gets its address from the network it joins.

## What the service does

1. It reads the file. With no file it ends at once.
2. It configures each `auto` and `allow-hotplug` interface as soon as the interface exists. `wlan0` and
   `ap0` appear when the radio starts.
3. It ends when every listed interface is configured. The address stays until the board restarts,
   even when the link comes and goes.

The full images start it at boot. Another image lists it in its `init.yaml`:

```yaml
- path: /bin/networking.dap
  restart: no
```

It takes no argument.

## The interfaces file

| Path | Role |
| --- | --- |
| `/data/network/interfaces` | Your file. When it exists, it is the whole configuration |
| `/etc/network/interfaces` | The image's file, read only when you have none. No image ships one today |

`/data` is the board's internal flash: it survives an update of DuneOS.

A complete example, with the WiFi as a member of a network and an access point with its own addresses:

```text
allow-hotplug wlan0
iface wlan0 inet dhcp
    metric 600

allow-hotplug ap0
iface ap0 inet static
    address 192.168.5.1/24
```

| Line | Meaning |
| --- | --- |
| `auto NAME...` | Configured by the service, and by `ifup -a` |
| `allow-hotplug NAME...` | Configured by the service only |
| `iface NAME inet static` | A fixed address |
| `iface NAME inet dhcp` | An address given by the network |
| `iface NAME inet manual` | Brings the interface up and sets nothing else |
| `iface lo inet loopback` | Accepted, does nothing |
| `address A.B.C.D[/PREFIX]` | `static` only |
| `netmask A.B.C.D` | `static` only. It must agree with a `/PREFIX`. Without either, it is 255.255.255.0 |
| `gateway A.B.C.D` | `static` or `dhcp`. The default route |
| `metric N` | `static` or `dhcp`. The usable interface with the lowest metric carries the default route |
| `source PATH` | Reads another file, one level deep, with no `*` in the name |
| `# ...` | A comment |

Any other line is refused by name, with its line number, for example
`networking: unsupported option 'pre-up' (line 3)`. The stanza that holds it is skipped and the others
still apply. That covers `inet6`, `inet ppp`, the `pre-up`, `up`, `down` and `post-` hooks,
`dns-nameservers`, `hwaddress`, `wpa-*`, `mapping` and `source-directory`.

## Per interface

- **`wlan0`**: the file only sets the address side. Which network to join is the job of
  [wpa_supplicant](../wpa_supplicant/README.md).
- **`ap0`**: see [hostapd](../hostapd/README.md) for the network itself and
  [dnsmasq](../dnsmasq/README.md) to give addresses to the devices that join it.
- **`eth0`**: the same rules, on a board with an Ethernet port.

## For developers

`/run/network/ifstate` holds one `NAME=NAME` line per configured interface, as on Debian. It is empty
after a restart. While the service still waits for an interface, the message `RELOAD`, sent with
`duneos_send`, makes it read the file again and apply the stanzas that changed.

This is a subset of Debian's ifupdown. Debian needs `networking` and udev for the two kinds of
interfaces; here one service does both.
[Network interfaces](../../../docs/dev/networking.md) describes what lies under it.
