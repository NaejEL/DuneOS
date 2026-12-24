# ifdown

Takes a network interface down, and keeps it down until you bring it up again.

## Example

```text
$ ifdown wlan0
$ ifup wlan0
$ wpa_cli reconnect
```

The first line drops the WiFi connection and stops the board from joining again. The other two bring
it back.

## Usage

```text
ifdown [-a] [-n] [-v] [-f] [-i FILE] [INTERFACE...]
```

The options are those of [ifup](../ifup/README.md), and `-a` goes through the `auto` interfaces in
reverse order.

`ifdown` works on interfaces that the `interfaces` file describes and that `ifup` or the
[networking](../../networking/README.md) service brought up. For another one it prints
`interface wlan0 not configured`, or `unknown interface wlan0` when the file does not name it, and
does nothing. Use `-f` for the first case, or [`ifconfig wlan0 down`](../ifconfig/README.md), which
needs no file.

On an interface with a fixed address it also stops the DHCP server that runs there. The address is
kept, so a later `ifup` restores the same link.
