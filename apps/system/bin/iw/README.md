# iw

Scans for WiFi networks, joins one, and shows or drops the WiFi link.

## Example

```text
$ iw scan
SSID                  RSSI  CH SEC
HomeNet                -48   6 secured
CafeGuest              -71  11 open
$ iw join HomeNet mysecret
$ iw status
state: up
ssid: HomeNet
rssi: -48 dBm
ip: 192.168.1.42
```

`iw` talks to the WiFi service, so `wifi_daemon` must be running (see
[`services`](../services/README.md)).

## Usage

```text
iw scan | status | join [--temp] <ssid> [psk] | disconnect | reconnect
```

| Command | What it does |
| --- | --- |
| `scan` | Lists the networks in range. Gives up after about 8 seconds. |
| `status` | Prints the state (`up`, `connecting` or `down`), the network, the signal and the IP address. |
| `join <ssid> [psk]` | Connects to the network. With a `psk` (the password) it is saved in `known.yaml`, and the board joins it again on its own later. |
| `join --temp <ssid>` | Connects to an open network for this session only, nothing is saved. |
| `disconnect` | Drops the link. The board does not reconnect by itself. |
| `reconnect` | Allows automatic connection to the best known network again. |

`join --temp` refuses a secured network, and if the attempt fails it does not
retry. An SSID is at most 32 characters.

`iw` returns status 2 for bad usage and 1 when a command fails.

To turn the radio side off and on, see [`ifconfig`](../ifconfig/README.md).
