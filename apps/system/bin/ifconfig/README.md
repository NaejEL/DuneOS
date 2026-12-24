# ifconfig

Shows the network interfaces and their addresses, and turns an interface on or off.

## Example

```text
$ ifconfig wlan0
wlan0: flags=4163<UP,BROADCAST,RUNNING,MULTICAST>  mtu 1500
       inet 192.168.1.50  netmask 255.255.255.0
       ether 02:11:22:33:44:55
       RX packets 10  bytes 1500  errors 1  dropped 2
       TX packets 7  bytes 900  errors 0  dropped 3
```

The board's address is the one after `inet`. No `inet` line means it has none yet. `RUNNING` means the
link is up: the WiFi is joined, or the cable is plugged in.

## Usage

| Command | What it does |
| --- | --- |
| `ifconfig` | Lists every interface |
| `ifconfig wlan0` | Shows one |
| `ifconfig wlan0 down` | Switches it off |
| `ifconfig wlan0 up` | Switches it on again |

| Interface | What it is |
| --- | --- |
| `wlan0` | The WiFi, as a member of a network |
| `ap0` | The board's own WiFi network, see [hostapd](../../hostapd/README.md) |
| `eth0` | The Ethernet port, on boards that have one |
| `lo` | The board talking to itself |

While `wlan0` is down, WiFi scans and joins are refused. When nothing else needs the radio, WiFi gives
back its memory. After `up`, type [`wpa_cli reconnect`](../wpa_cli/README.md) if the board does not join
again by itself.

`ifconfig` cannot set an address: write it in the [`interfaces` file](../../networking/README.md) and use
[`ifup`](../ifup/README.md). The default route is shown by [`route`](../route/README.md).

An unknown interface, a refusal or a wrong command prints a message and ends with a status other than 0.
