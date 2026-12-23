# wpa_supplicant, wpa_supplicant.conf and wpa_cli

`wpa_supplicant` is the WiFi station daemon. It follows the Linux daemon's name, its flags, its configuration file and its control verbs, as a documented subset. It keeps the list of saved networks, joins the best one in range, reconnects after a loss, and answers `wpa_cli`, `iw`, Settings and the WiFi app.

```text
wpa_supplicant [-B] [-i wlan0] [-c FILE]
```

| Flag | Meaning |
| --- | --- |
| `-i IF` | The interface. Default `wlan0`, the only one the radio has. |
| `-c FILE` | The configuration file (under 48 characters). Default: see below. |
| `-B` | Accepted and ignored: DuneOS daemons always run in the foreground. Start it in the background with `run -b wpa_supplicant`. |

Any other flag, a flag without its value, or a value that is too long is refused with `usage: wpa_supplicant [-B] [-i wlan0] [-c FILE]` and exit status 1. A refused configuration file ends the daemon with exit status 2 and one error line.

It does not bring the radio up at start: WiFi takes about 40 to 50 KiB of internal RAM, which would starve the launch of the home app. The first scan or connect starts it, so with no saved network and no request the radio never comes up.

## Where the configuration is

| Order | File | Meaning |
| --- | --- | --- |
| 1 | `-c FILE` | used alone when given |
| 2 | `/data/wpa_supplicant/wpa_supplicant.conf` | the copy you edit and the daemon saves; survives a re-flash |
| 3 | `/etc/wpa_supplicant/wpa_supplicant.conf` | the board's seed, read only when there is no data copy |

The first file that exists wins, whole. They are never merged. `/data` is the board's internal flash, not the SD card, and is not visible over MTP.

Edit it on the device and restart the daemon:

```text
mkdir /data/wpa_supplicant
nano /data/wpa_supplicant/wpa_supplicant.conf
restart wpa_supplicant
```

or drive the running daemon with `wpa_cli` and finish with `wpa_cli save_config`.

## wpa_supplicant.conf

```text
ctrl_interface=DIR_OR_NAME
update_config=1

network={
	ssid="MyNetwork"
	psk="MyPassword"
	key_mgmt=WPA-PSK
	priority=5
	scan_ssid=1
	disabled=1
}
```

`#` starts a comment, blank lines are skipped, a trailing CR is stripped. Lines are at most 159 characters. Up to 16 networks; a network's id is its position in the file, counting from 0.

| Key | Where | Meaning |
| --- | --- | --- |
| `ctrl_interface=` | top | Accepted and kept, otherwise ignored: there is no socket (see the deviations). |
| `update_config=1` | top | Lets `SAVE_CONFIG` write the file back. `0` is accepted. Without `1`, `SAVE_CONFIG` answers `FAIL`. |
| `network={` ... `}` | top | One saved network. The line is exactly `network={` and the block ends with a line `}`. |
| `ssid="..."` | network | Required. 1 to 32 characters in double quotes, no control characters, no `"` inside. |
| `psk="..."` or `psk=<64 hex>` | network | A passphrase of 8 to 63 characters in quotes, or 64 hex digits unquoted. Required unless `key_mgmt=NONE`. |
| `key_mgmt=` | network | `WPA-PSK`, `SAE` or `NONE` (an open network). |
| `priority=N` | network | An integer from -9999 to 9999. Higher wins when several saved networks are in range; the first in the file wins a tie. Default 0. |
| `scan_ssid=` | network | `0` or `1`. |
| `disabled=` | network | `0` or `1`. A disabled network is never joined. |

`SAVE_CONFIG` writes one canonical form: a tab for the indent, the keys in the order above, only those set. A file in that form is read and written back byte for byte. Comments are not kept, and a session-only network is never written.

### Refused constructs

A file with one refused line is refused whole, and nothing is joined from it. The error names the line and the key and never the value, so it never carries a passphrase.

| Construct | Message |
| --- | --- |
| any other top-level key (`country`, `ap_scan`, `eapol_version`) | `wpa_supplicant.conf: line N: unsupported key 'country'` |
| any other key in a network (`eap`, `pairwise`, `group`, `proto`, `bssid`, `identity`, `pmf`) | `wpa_supplicant.conf: line N: unsupported key 'eap'` |
| a value that does not fit a key (a short passphrase, an unquoted ssid, `key_mgmt=WPA-EAP`, `priority=x`) | `wpa_supplicant.conf: line N: invalid value 'psk'` |
| a line that has no `=` (a `network` line without `={` among them) | `wpa_supplicant.conf: line N: not a key=value line` |
| a line over the limit | `wpa_supplicant.conf: line N: line too long` |
| a network with no `ssid` | `wpa_supplicant.conf: line N: missing 'ssid'` (N is the line of `network={`) |
| a network with no `psk` and not `key_mgmt=NONE` | `wpa_supplicant.conf: line N: missing 'psk'` |
| a block never closed | `wpa_supplicant.conf: line N: not closed 'network'` |
| a 17th network | `wpa_supplicant.conf: line N: too many networks 'network'` |

No enterprise network (WPA-EAP) is supported, and no network can be joined by BSSID.

## Joining

At start, and when the link is lost, the daemon scans and joins the saved network in range with the highest `priority`. A failed attempt is retried with a growing delay up to 60 seconds. The log keeps three lines per kind of fault until the next success. `DISCONNECT` (and `ifdown wlan0`) stops the retries until `RECONNECT` (or `wpa_cli reconnect`).

A network joined with `iw dev wlan0 connect SSID` (an open network) is session-only: it is marked `duneos_temp`, never saved, never retried, and forgotten when the link goes. `wpa_cli select_network` on an open network you added and did not save is not session-only unless you set `duneos_temp 1` on it; the next `save_config` writes it.

## Control interface

There is no control socket. A client sends a request line to the daemon, and reads the answer from a file:

1. A request of up to 59 bytes is the daemon's mailbox message itself. A longer one, such as a `SET_NETWORK` with a passphrase, is written to `/run/wpa_req` and the mailbox carries only `CTRL`. The daemon wipes `/run/wpa_req` once it has read it.
2. The daemon writes `/run/wpa_reply`: one sequence byte, then the reply text, at most 2800 bytes. The client waits for the sequence byte to change.

An app in C uses `<duneos/wpa_client.h>` (`wpa_client_request()`), which does both steps. A request with no daemon running fails with `ENOENT`, and one with no answer in time with `ETIMEDOUT`.

### Verbs

Replies have wpa_supplicant's shapes: `OK`, `FAIL`, a network id, or a table. An unknown verb answers `UNKNOWN COMMAND`.

| Verb | Reply |
| --- | --- |
| `PING` | `PONG` |
| `STATUS` | lines `ssid=`, `id=` (when joined or joining), `mode=station`, `wpa_state=` (`COMPLETED`, `ASSOCIATING` or `DISCONNECTED`), `ip_address=` (when up) |
| `SCAN` | `OK`, `FAIL-BUSY` when the radio is busy, else `FAIL` |
| `SCAN_RESULTS` | the header `bssid / frequency / signal level / flags / ssid`, then one tab-separated row per access point (up to 32) |
| `LIST_NETWORKS` | the header `network id / ssid / bssid / flags`, then one row per network, with `[CURRENT]` and `[DISABLED]` |
| `ADD_NETWORK` | the new id, or `FAIL` when the 16 slots are full |
| `SET_NETWORK ID VAR VALUE` | `OK`, or `FAIL` for an unknown id, variable or invalid value. Variables: `ssid`, `psk`, `key_mgmt`, `priority`, `scan_ssid`, `disabled`, with the values of the file (strings in double quotes), and `duneos_temp` (0 or 1, a DuneOS addition with no wpa_supplicant counterpart: a network marked 1 is never written by `SAVE_CONFIG` and is forgotten when the link goes; it is refused in the file). |
| `GET_NETWORK ID VAR` | the value; `FAIL` for `psk` (a key is never read back) and for a variable that is not set |
| `SELECT_NETWORK ID` | `OK` when the join starts, `FAIL` for a disabled or incomplete network or a failed join |
| `ENABLE_NETWORK ID`, `DISABLE_NETWORK ID` | `OK` or `FAIL` |
| `REMOVE_NETWORK ID` | `OK` or `FAIL` |
| `SAVE_CONFIG` | `OK`, or `FAIL` without `update_config=1` or when the write failed |
| `DISCONNECT`, `RECONNECT` | `OK` |
| `DUNEOS_SURVEY_PASSIVE` | like `SCAN_RESULTS`, listening instead of probing |

Verb names are case sensitive and upper case on the wire.

### wpa_cli

`wpa_cli [-i wlan0] <command> [args]` turns the lower case command into the verb and prints the reply; it exits 1 when the reply starts with `FAIL`. `-i` accepts only `wlan0`.

| Command | Arguments |
| --- | --- |
| `ping`, `status`, `scan`, `scan_results`, `list_networks`, `add_network`, `save_config`, `disconnect`, `reconnect` | none |
| `set_network` | `ID VAR VALUE` (the value is the rest of the line) |
| `get_network` | `ID VAR` |
| `select_network`, `enable_network`, `disable_network`, `remove_network` | `ID` |

An id is digits only. Quote a string value so the shell passes the double quotes on:

```text
wpa_cli add_network
wpa_cli set_network 0 ssid '"MyNetwork"'
wpa_cli set_network 0 psk '"MyPassword"'
wpa_cli select_network 0
wpa_cli save_config
```

`iw dev wlan0 scan passive` sends `DUNEOS_SURVEY_PASSIVE`.

## Moving off known.yaml

Earlier versions kept the networks in `/data/wifi/known.yaml`. The first time the new daemon starts with no `/data/wpa_supplicant/wpa_supplicant.conf`:

1. It reads the networks of `/data/wifi/known.yaml`, else the board's `/etc/wifi/known.yaml` seed, and merges the single network of the legacy `/etc/wifi_daemon/config.yaml`.
2. It writes the new data file once, with every network, and logs `migrated N networks from known.yaml` (and `skipped N networks whose key is not a valid WPA key` for entries it cannot carry). It never logs a key.
3. From then on it reads only the new file. The old files are left where they are and never read again; delete them yourself when you no longer need them.

If the write fails, WiFi keeps working from the migrated list in memory, and the migration runs again at the next start. If the board has no `known.yaml` and no data file, it reads the board's `/etc/wpa_supplicant/wpa_supplicant.conf`.

## The /run files

`/run` is a second mount of the same RAM store as `/tmp`, so it costs no extra RAM and is empty after every boot. The daemons and the kernel publish their state there.

| File | Written by | Holds |
| --- | --- | --- |
| `/run/wifi` | `wpa_supplicant` | the WiFi state record the Settings app and the status bars read (binary) |
| `/run/net_status` | `wpa_supplicant` | text `ip=`, `gw=`, `netmask=`, `ssid=`, `rssi=` that `ifconfig` reads |
| `/run/wpa_req` | `wpa_cli` and apps | a control request too long for the mailbox, wiped once read |
| `/run/wpa_reply` | `wpa_supplicant` | the last control reply (sequence byte, then text) |
| `/run/kbd` | `kb_iomatrix` | the keyboard modifier state (binary) |
| `/run/stack` | the kernel | the boot stack record (binary) |
| `/run/netmem`, `/run/lwipstats` | the kernel | the network memory ledger and, in calibration builds, lwIP's pools |
| `/run/companions` | `fwupdmgr` | the companion chips found |
| `/run/hostapd`, `/run/dnsmasq` | `hostapd`, `dnsmasq` | the daemons' state (`hostapd_cli status`) |
| `/run/network/ifstate` | `ifup`, `ifdown` | the configured interfaces |

Earlier versions used `/tmp/state/` and `/tmp/net_status`; nothing reads those now.

## Time

`wpa_supplicant` does not set the clock. On boards with no PSRAM it starts `ntpd -q` after each link-up and every hour while connected; on boards with PSRAM `ntpd` may stay resident. See [ntpd](ntpd.md).

## Deviations from Linux

| What | Linux | DuneOS |
| --- | --- | --- |
| Control interface | a Unix socket in `/var/run/wpa_supplicant/<if>`, read by `wpa_cli` | none: DuneOS has no `AF_UNIX` socket. Requests go through the app mailbox (or `/run/wpa_req`) and answers through `/run/wpa_reply`. `ctrl_interface=` is accepted and ignored. |
| `DUNEOS_SURVEY_PASSIVE` | not a verb | an extension verb: `wpa_ctrl` has no request that listens without probing. Linux does it with `iw dev wlan0 scan passive`, which is wired to this verb. |
| Configuration | the full file: EAP, several protocols, BSSID | the subset above; every other key is refused by name |
| Interfaces | any | `wlan0` only |
| `GET_NETWORK ID psk` | `FAIL` | `FAIL`, as on Linux |
| Daemon | `-B` forks | always the foreground; `-B` accepted |
| Clock | not wpa_supplicant's job | the same: `ntpd` does it |

The daemon writes its log lines to the kernel ring (`/dev/kmsg`), where `syslogd` collects them; it opens no log file of its own.
