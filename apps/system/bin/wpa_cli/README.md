# wpa_cli

Joins, saves and forgets WiFi networks from the command line.

## Example

Join a network for the first time and save it:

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

`add_network` prints a number, here `0`: use it in the next lines. The name and the password go
between double quotes, inside single quotes so that the shell leaves the double ones alone. From then on
the board joins this network by itself.

The first line starts the WiFi service, [wpa_supplicant](../../wpa_supplicant/README.md); skip it when it
is already running. On a board with a screen, the [wifi](../../../user/wifi/README.md) app does all this
from a list.

## Usage

```text
wpa_cli [-i wlan0] COMMAND [ARGUMENTS]
```

| Command | What it does |
| --- | --- |
| `status` | Shows the network, the state (`wpa_state=COMPLETED` when connected) and the address |
| `scan`, then `scan_results` | Looks for networks and lists them |
| `list_networks` | Lists the saved networks with their number |
| `add_network` | Makes a new empty entry and prints its number |
| `set_network ID NAME VALUE` | Sets one value of an entry |
| `get_network ID NAME` | Shows one value. A password is never shown: the answer is `FAIL` |
| `select_network ID` | Joins this network now |
| `enable_network ID`, `disable_network ID` | Allows or forbids joining it |
| `remove_network ID` | Forgets it |
| `save_config` | Writes the changes to the file. Without it they are lost at the next start |
| `disconnect` | Leaves the network and stays off |
| `reconnect` | Joins again |
| `ping` | Answers `PONG` when the service is there |

The values you can set are `ssid`, `psk` (the password, 8 to 63 characters), `key_mgmt`, `priority`,
`scan_ssid` and `disabled`. They are the lines of the
[configuration file](../../wpa_supplicant/README.md#the-configuration-file). For an open network, set
`key_mgmt` to `NONE` and no `psk`.

> **Warning:** the shell remembers the last lines you typed, this password included: the Up arrow shows
> it again.

## When it fails

A reply that starts with `FAIL` ends with status 1.

- `wpa_supplicant not running`: start the service, as in the example.
- `FAIL` after `select_network`: the password is wrong, or the network is out of range.
- `FAIL` after `save_config`: there was not enough memory, or the file has no `update_config=1` line.
  Stop an app and try again.

Unlike on Linux, `wpa_cli` alone does not open an interactive mode: it always takes a command.
