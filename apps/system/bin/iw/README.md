# iw

Shows the WiFi networks around you and the one you are connected to.

## Example

```text
$ iw dev wlan0 scan
BSS 00:00:00:00:00:00(on wlan0)
	freq: 2437
	signal: -45.00 dBm
	SSID: cafe
	capability: ESS Privacy
$ iw dev wlan0 link
Connected to 00:00:00:00:00:00 (on wlan0)
	SSID: cafe
	signal: -50 dBm
```

`Privacy` means the network asks for a password. A signal closer to 0 is stronger.

`iw` asks the WiFi service, [wpa_supplicant](../../wpa_supplicant/README.md), which must be running: start
it with `wpa_supplicant > /dev/null 2>&1 &`.

## Usage

| Command | What it does |
| --- | --- |
| `iw dev` | Names the WiFi interface: `wlan0` |
| `iw dev wlan0 scan` | Lists up to 16 networks |
| `iw dev wlan0 scan passive` | The same, but the board only listens and sends nothing |
| `iw dev wlan0 link` | Shows the current connection, or `Not connected.` |
| `iw dev wlan0 connect NAME` | Joins an open network, for this time only |
| `iw dev wlan0 disconnect` | Leaves the network. The board does not join again by itself |

To join a network that has a password, or to save one, use [`wpa_cli`](../wpa_cli/README.md).

A network joined with `connect` is not saved: it is forgotten when the link is lost, and a failed attempt
is not tried again.

The address of the access point is always shown as `00:00:00:00:00:00`: the radio does not give it.

A failure prints the reason and ends with status 1.
