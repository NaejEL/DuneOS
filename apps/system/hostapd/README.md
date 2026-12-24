# hostapd

Makes the board open its own WiFi network, that a phone or another board can join.

## Example

An open network called `my-board`:

```text
$ mkdir /data/hostapd
$ echo interface=ap0 > /data/hostapd/hostapd.conf
$ echo ssid=my-board >> /data/hostapd/hostapd.conf
$ echo channel=1 >> /data/hostapd/hostapd.conf
$ hostapd > /dev/null 2>&1 &
$ hostapd_cli status
```

The board is at `192.168.4.1` and gives the devices that join `192.168.4.2` to `192.168.4.9`.

[Your own WiFi network](../../../docs/user/access-point.md) shows the same thing from the Settings app, and
who can read the passphrase. [`hostapd_cli`](../bin/hostapd_cli/README.md) turns the network on and off and
applies a change.

It needs a board with its own WiFi radio. A board whose WiFi is a companion chip has no access point.

## Usage

```text
hostapd [FILE]
```

It takes no option. Nothing starts it at boot: start it by hand, or from an `init.yaml` of your own.

## Protect the network with a passphrase

Add these three lines, then a fourth with the key `wpa_passphrase`, an equal sign and your passphrase of 8
to 63 characters:

```text
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
```

This is what Settings writes. Then type `hostapd_cli reload`.

## The configuration file

It reads the file you name, else `/data/hostapd/hostapd.conf`, else `/etc/hostapd/hostapd.conf`. The first
one that exists is the whole configuration. With no file, or a refused one, it keeps running with the
network off, and `hostapd_cli status` says why.

Lines are `key=value` and `#` starts a comment. When a key appears twice, the last one wins.

| Key | Values | Notes |
| --- | --- | --- |
| `interface` | `ap0` | The only access point interface |
| `ssid` | 1 to 32 bytes | Required. The name of the network |
| `channel` | 1 to 13 | 1 by default. `0` (automatic) is refused |
| `hw_mode` | `g` | |
| `wpa` | absent, `0`, `1`, `2`, `3` | Absent or `0`: an open network. `1` WPA, `2` WPA2, `3` both |
| `wpa_passphrase` | 8 to 63 bytes | Required with `wpa` 1, 2 or 3, ignored otherwise |
| `wpa_key_mgmt` | `WPA-PSK`, `SAE`, `WPA-PSK SAE` | `WPA-PSK` by default. `SAE` is WPA3 |
| `wpa_pairwise` | `TKIP`, `CCMP`, `TKIP CCMP`, `GCMP`, `GCMP-256` | For `wpa` 1 and 3. `TKIP` by default |
| `rsn_pairwise` | the same | For `wpa` 2 and 3. The value of `wpa_pairwise` by default |
| `ieee80211w` | `1` (possible), `2` (required) | Protected management frames, with `wpa=2`. `0` is refused |

Any other key refuses the whole file, for example `hostapd: unsupported key 'driver' (line 4)`. A file copied
from a Linux guide often holds `driver` or `ctrl_interface`: delete the line and reload.

Write `rsn_pairwise=CCMP` with `wpa=2`: without it the cipher is TKIP, as on Linux, and recent phones may
refuse it.

### Combinations that are refused

- `wpa=3` needs the same ciphers in `wpa_pairwise` and `rsn_pairwise`.
- `SAE` works with `wpa=2` only, without TKIP. Alone it needs `ieee80211w` absent or `2`; `WPA-PSK SAE` needs
  it absent or `1`.
- `GCMP` and `GCMP-256` work with `wpa=2` only.
- What the radio of the board cannot do (GCMP on a plain ESP32, for example) is refused when the network
  starts: the state then holds `error=ENOTSUP` and names the key.

## Your own addresses

When [`networking`](../networking/README.md) or `ifup` gives `ap0` a fixed address, hostapd uses it and does
not give addresses to the devices any more: add [dnsmasq](../dnsmasq/README.md) for that. If the address
comes after hostapd started, the network restarts within two seconds to take it.

## The state file

`/run/hostapd` is what `hostapd_cli status` prints.

| Key | Meaning |
| --- | --- |
| `state` | `ENABLED` or `DISABLED` |
| `error` | The name of the error, or `none` |
| `detail` | The refused key and its line, when there is one |
| `ssid`, `channel`, `wpa`, `key_mgmt`, `pairwise` | What was last asked for |
| `num_sta` | How many devices are connected |
| `address` | The address of `ap0` |
| `owner` | The process that holds the access point. With `error=EBUSY`, it is another app |
| `seq` | Counts the answers |

When the network cannot start for lack of memory or because of the radio, it tries again after 5, 10, 20, 40,
then every 60 seconds. Other errors wait for `hostapd_cli enable` or `reload`.

## Differences from Linux

- One interface, `ap0`, and the keys above.
- There is no control socket: `hostapd_cli` sends the messages `ENABLE`, `DISABLE`, `RELOAD` and `STATUS` with
  `duneos_send`, and reads the state file.
- Without a fixed address, `ap0` gets the built-in one and its own DHCP server. On Linux hostapd leaves
  addresses alone.
