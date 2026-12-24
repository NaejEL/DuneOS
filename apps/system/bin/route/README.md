# route

Shows which way network traffic leaves the board.

## Example

```text
$ route -n
Kernel IP routing table
Destination     Gateway         Genmask         Flags Metric Ref    Use Iface
0.0.0.0         192.168.1.1     0.0.0.0         UG    0      0          0 wlan0
```

The line that starts with `0.0.0.0` is the default route: everything that is not on the local network
goes to `192.168.1.1` through the WiFi interface `wlan0`. With no such line, the board cannot reach
the internet.

## Usage

```text
route [-n]
```

Addresses are always shown as numbers, with or without `-n`.

`route` only shows the table. The default route follows the interfaces: the usable one with the
lowest metric wins. To set a gateway or a metric, write it in the
[`interfaces` file](../../networking/README.md).

See also: [ifconfig](../ifconfig/README.md), [ping](../ping/README.md).
