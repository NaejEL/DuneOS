# ifconfig

Shows the network interfaces and their addresses, and turns an interface on or off.

## Example

```text
$ ifconfig
wlan0: flags=69<UP,BROADCAST,RUNNING>
       inet 192.168.1.42  netmask 255.255.255.0
       ether 24:6f:28:aa:bb:cc
       RX packets 812  bytes 94310  errors 0  dropped 0
       TX packets 640  bytes 51022  errors 0  dropped 0
       ssid: HomeNet  signal: -48 dBm
default via 192.168.1.1 dev wlan0
```

The last line is the default route, or `no default route`.

## Usage

```text
ifconfig [<interface> [up|down]]
```

| Form | What it does |
| --- | --- |
| `ifconfig` | Lists every interface, then the default route. |
| `ifconfig wlan0` | Shows one interface. |
| `ifconfig wlan0 down` | Switches the interface off. |
| `ifconfig wlan0 up` | Switches it on again. |

While `wlan0` is down, WiFi scans and joins are refused until you bring it
up. If the board does not rejoin by itself after `up`, run
[`iw reconnect`](../iw/README.md).

`ifconfig` returns status 2 for bad usage. Other failures, such as an
unknown interface, return 1 with a message like `no such interface` or
`operation not permitted`.
