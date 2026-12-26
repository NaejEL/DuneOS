# wpa_supplicant

Connects the board to your WiFi, and joins it again whenever the link is lost.

## Example

You seldom type its name: the [wifi](../../user/wifi/README.md) app starts it, shows the networks and saves the
one you pick. Without a screen, start it and use [`wpa_cli`](../bin/wpa_cli/README.md):

```text
$ wpa_supplicant > /dev/null 2>&1 &
$ wpa_cli add_network
0
$ wpa_cli set_network 0 ssid '"MyNetwork"'
OK
$ wpa_cli set_network 0 psk '"MyPassword"'
OK
$ wpa_cli select_network 0
OK
$ wpa_cli save_config
OK
```

From then on, the board joins this network by itself each time the service runs. To have it at every start, list
`/bin/wpa_supplicant.dap` in the `init.yaml` of your image.

## How it chooses a network

It scans, then joins the saved network with the highest `priority` among those in range. After a failure it
tries again, waiting longer each time, up to a minute. `wpa_cli disconnect` and `ifdown wlan0` stop the attempts
until `wpa_cli reconnect`.

The radio stays off until it is needed: with no saved network and no request, it is never switched on.

A network joined with [`iw dev wlan0 connect`](../bin/iw/README.md) is for one time: it is never saved and never
tried again.

It also has the clock set, by [ntpd](../ntpd/README.md), after it joined and then every hour.

## Usage

```text
wpa_supplicant [-i wlan0] [-c FILE]
```

| Option | What it does |
| --- | --- |
| `-c FILE` | Read this configuration file, and save to it |
| `-i wlan0` | The interface. `wlan0` is the only one |

`-B` is refused by name, before any file or radio is touched: `wpa_supplicant: -B is not supported, use 'wpa_supplicant &'`, exit status 1. DuneOS has no `fork` and no way for a running program to leave its parent, so start the daemon with `wpa_supplicant &` (a job of the shell that read the line, which ends with that shell) or, to outlive it, with `start-stop-daemon -S -b -x wpa_supplicant`. A telnet session's jobs end with the session, so use `start-stop-daemon` there.

A second copy refuses to run: when another running program of that name exists it prints `wpa_supplicant: already running` on standard error and in the kernel ring, and exits with status 1 before it writes a state file or touches the radio. A stopped service does not count; after `service wpa_supplicant stop`, wait about a second before starting it again, because a stopping daemon still counts until it has left.

## The configuration file

`/data/wpa_supplicant/wpa_supplicant.conf` when it exists, else the one of the image,
`/etc/wpa_supplicant/wpa_supplicant.conf`. The commands above write it. You can also do it yourself:

```text
$ mkdir /data/wpa_supplicant
$ edit /data/wpa_supplicant/wpa_supplicant.conf
```

```text
update_config=1

network={
	ssid="MyNetwork"
	psk="MyPassword"
	priority=5
}
```

Then stop the service and start it again.

| Line | Meaning |
| --- | --- |
| `update_config=1` | Lets `wpa_cli save_config` write the file. Without it the answer is `FAIL` |
| `network={` ... `}` | One saved network. Up to 16 |
| `ssid="NAME"` | Required. 1 to 32 characters |
| `psk="PASSWORD"` | 8 to 63 characters, or 64 hexadecimal digits without quotes. Required unless the network is open |
| `key_mgmt=` | `WPA-PSK`, `SAE` (WPA3) or `NONE` (an open network) |
| `priority=N` | -9999 to 9999, 0 by default. The highest wins, and the first in the file when two are equal |
| `scan_ssid=` | `0` or `1` |
| `disabled=1` | Keep it, but never join it |
| `ctrl_interface=` | Accepted, ignored |

`#` starts a comment, and a line has at most 159 characters. `save_config` writes the file anew: your comments
are lost.

A file with one line it does not know is refused whole, and nothing is joined from it. The message names the line
and the word, never the value: `wpa_supplicant.conf: line 4: cannot use 'country'`. Company networks (WPA-EAP) and
the choice of an access point by its address (`bssid`) are not supported.

> **Warning:** the passwords are in clear text in the board's own flash. Any app that may read files can read them.
> They are not visible over USB file transfer and never go on the SD card.

## Differences from Linux

- The board has no Unix sockets. `wpa_cli`, `iw` and the apps talk to the service as described in
  [the control interface](control-interface.md).
- One interface, `wlan0`, and the lines above.
- It always stays in the foreground; `-B` is refused by name.
