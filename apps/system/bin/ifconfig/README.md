# ifconfig

Shows the network interfaces and their addresses, and turns an interface on or off.

## Example

```text
$ ifconfig
```

Each interface gets a block: its flags, its address and netmask, its hardware
address, the packets received and sent, and for WiFi the network name and signal.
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
up. When nothing else needs the radio, WiFi gives back its memory. If the board does not rejoin by itself after `up`, run
[`iw reconnect`](../iw/README.md).

`ifconfig` returns status 2 for bad usage. Other failures, such as an
unknown interface, return 1 with a message like `no such interface` or
`operation not permitted`.
