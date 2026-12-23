# hostapd and hostapd.conf

`hostapd` is the daemon that owns the board's access point on `ap0`. It reads a subset of
Linux's `hostapd.conf`, starts the soft-AP from it, and answers `hostapd_cli`. It starts
nothing by itself at boot: start it with `run -b hostapd`, or from an `init.yaml` of your own.

```
hostapd [<config file>]
```

It takes no option: a flag or a second argument is refused with exit status 1.

The file is the first that exists of: the argument, `/data/hostapd/hostapd.conf`,
`/etc/hostapd/hostapd.conf`. The whole file wins: a `/data` file that does not parse is not
replaced by the `/etc` one. With no file, or a refused one, hostapd keeps running with the AP
down and publishes the error (`hostapd_cli status`).

A minimal open network:

```
interface=ap0
ssid=duneos-ap
channel=1
hw_mode=g
```

A WPA2 network (what Settings writes):

```
interface=ap0
ssid=duneos-ap
channel=1
hw_mode=g
wpa=2
wpa_key_mgmt=WPA-PSK
rsn_pairwise=CCMP
wpa_passphrase=choose-a-long-one
```

Write it on the device with `edit /data/hostapd/hostapd.conf`, or with `mkdir` and
`echo ... >` / `echo ... >>`. Lines are `key=value`; `#` starts a comment; blank lines and a
trailing CR are skipped. When a key appears twice the last one wins.

## Accepted keys

| Key | Values | Notes |
| --- | --- | --- |
| `interface` | `ap0` | The only AP interface. Any other value is refused, and the message says the AP interface is `ap0`. |
| `ssid` | 1 to 32 bytes | Required. |
| `channel` | 1 to 13 | Default 1. `0` (automatic selection) is refused. |
| `hw_mode` | `g` | Other values are refused. |
| `wpa` | absent, `0`, `1`, `2`, `3` | Absent or `0` gives an open AP. `1` WPA, `2` WPA2 (RSN), `3` both. |
| `wpa_passphrase` | 8 to 63 bytes | Required with `wpa` 1, 2 or 3. With `wpa` absent or `0` it is ignored, as in hostapd. |
| `wpa_key_mgmt` | `WPA-PSK`, `SAE`, `WPA-PSK SAE` | Default `WPA-PSK`. `WPA-PSK-SHA256`, `SAE-EXT-KEY`, `FT-PSK`, `WPA-EAP` and the rest are refused. |
| `wpa_pairwise` | `TKIP`, `CCMP`, `TKIP CCMP`, `GCMP`, `GCMP-256` | For `wpa=1` and `wpa=3`. Default `TKIP`. |
| `rsn_pairwise` | same values | For `wpa=2` and `wpa=3`. Default: the `wpa_pairwise` value. `CCMP-256` is refused. |
| `ieee80211w` | `1` (capable), `2` (required) | `0` is refused: the radio is always capable. |

Any other key is refused with `hostapd: unsupported key '<key>' (line <n>)`, for example
`driver`, `ctrl_interface`, `wpa_psk`, `sae_password`, `wep_key0`, `ignore_broadcast_ssid`. A
bad value prints `hostapd: invalid value for '<key>' (line <n>)`. In both cases the whole file
is refused. A file copied from a Linux howto is therefore refused until it is trimmed to the
keys above.

## What the security keys mean

- `wpa=1` is WPA-PSK with the `wpa_pairwise` cipher.
- `wpa=2` is WPA2 with `rsn_pairwise`.
- `wpa=3` is the mixed mode. The radio has one cipher set, so `wpa_pairwise` and
  `rsn_pairwise` must name the same set, otherwise the file is refused naming `rsn_pairwise`.
- `wpa_key_mgmt=SAE` is WPA3 only: protected management frames are required, and
  `ieee80211w=1` with it is refused. `WPA-PSK SAE` is the WPA2/WPA3 transition mode, with
  protected management frames capable; `ieee80211w=2` with it is refused.
- SAE is WPA2 (RSN) only: it is refused with `wpa=1` and `wpa=3`, and with a TKIP cipher.
- `ieee80211w` applies to `wpa=2` only.
- GCMP and GCMP-256 apply to `wpa=2` only.
- A mode the radio of the board cannot do (GCMP on a plain ESP32, SAE in a build without it,
  any access point on a board whose radio is a companion chip) is refused when the AP starts:
  the state reads `error=ENOTSUP` and `detail=` names the key.

## Named deviations from Linux hostapd

- DuneOS has one AP interface, so `interface` accepts `ap0` only.
- A `wpa=2` file with no cipher key gets TKIP, as hostapd does. Modern phones may refuse or
  slow down on TKIP: write `rsn_pairwise=CCMP`, as Settings does. The one exception: a file
  that asks for SAE and names no cipher at all gets CCMP, because SAE cannot use TKIP.
- When `ap0` has no address set by `ifup`, the start uses the built-in 192.168.4.1/24 and a
  DHCP pool of .2 to .9. Linux hostapd addresses nothing. When `ifup` has addressed `ap0`
  with an `inet static` stanza, the link comes up alone and the address is the one from
  `/etc/network/interfaces`. If `ifup ap0` runs after hostapd started with the built-in
  address, hostapd notices within 2 seconds, restarts the link without the built-in pool, and
  the address stays the one `ifup` set.
- No control socket: `hostapd_cli` talks to the daemon over `duneos_send` and reads
  `/run/hostapd`.
- `sae_password` is not accepted: the radio holds one password.

## Verbs and the state file

`hostapd_cli enable`, `disable`, `reload` and `status` send the verbs `ENABLE`, `DISABLE`,
`RELOAD` and `STATUS`. `reload` does nothing when the file is unchanged and restarts the link
when a key changed; when the new file is refused, a running AP is left as it was and the
error is reported. A refusal for lack of memory or an I/O error is retried at 5, 10, 20, 40
and then every 60 seconds; `EBUSY` (another app owns the AP), `ENOTSUP`, `EINVAL` and a
configuration error wait for `enable` or `reload`.

`/run/hostapd`:

| Key | Meaning |
| --- | --- |
| `state` | `ENABLED` or `DISABLED` |
| `error` | an errno name, or `none` (a DuneOS key) |
| `detail` | the refusal message naming the key and the line, empty when there is none (a DuneOS key) |
| `ssid`, `channel`, `wpa`, `key_mgmt`, `pairwise` | what was last asked for |
| `num_sta` | stations associated |
| `address` | the address of `ap0` |
| `owner` | the pid that owns the AP (when `error=EBUSY`, the other app's) |
| `seq` | counts the answers, so a client tells a new answer from an old one (a DuneOS key) |

## Who can read the passphrase

`/data/hostapd/hostapd.conf` is readable by every app whose manifest has the filesystem
read permission (for example `cat`, `grep`, `edit`, the shells, Settings and hostapd), and
writable by every app with the write permission. It is not readable from a PC over MTP, and it
never goes on the SD card. This is the same exposure as `/data/wpa_supplicant/wpa_supplicant.conf`. hostapd
itself never writes the passphrase to its state file, its log, stdout or stderr, and wipes
its copy in memory after starting the AP.

## Names and their Linux counterparts

| DuneOS | Linux counterpart / reason |
| --- | --- |
| `hostapd`, `/etc/hostapd/hostapd.conf` | hostapd, a subset; `/data/hostapd/hostapd.conf` overrides `/etc` |
| `hostapd_cli` | hostapd_cli, a subset |
| `/run/hostapd` | Linux has a control socket; DuneOS publishes a state file (ADR 044) |
