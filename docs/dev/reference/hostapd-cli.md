# hostapd_cli

Controls the [hostapd](hostapd-conf.md) daemon, after Linux's `hostapd_cli` (a subset).

```
hostapd_cli [-i ap0] status|all_sta|enable|disable|reload
```

| Command | What it does |
| --- | --- |
| `status` | Prints the lines of `/tmp/state/hostapd` (`state`, `error`, `detail`, `ssid`, `channel`, `wpa`, `key_mgmt`, `pairwise`, `num_sta`, `address`, `owner`, `seq`). Exit 1 when the state carries an error. |
| `all_sta` | Prints one line per associated station, its MAC address, followed by an `ip=` line when a lease is known (a DuneOS addition). |
| `enable` | Starts the AP from the configuration file. |
| `disable` | Stops the AP; hostapd keeps running. |
| `reload` | Reads the file again: nothing happens when it is unchanged, the AP restarts when a key changed, and a refused file leaves a running AP as it was. |

`enable`, `disable` and `reload` wait up to 10 seconds for hostapd's answer. They print `OK`
and exit 0 on success. On failure they print `error=<errno name>`, `detail=` (the refused key and
line) when there is one, and `owner=<pid>` when another app owns the AP, and exit 1.

With no daemon running, every command prints `hostapd_cli: hostapd not running` and exits 1.
`-i` accepts `ap0` only. An unknown command or option prints the usage and exits 1. These messages
go to stderr; `error=`, `detail=` and `owner=` are output.

`hostapd_cli` never takes or prints a passphrase.
