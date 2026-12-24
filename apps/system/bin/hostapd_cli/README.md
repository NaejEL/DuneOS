# hostapd_cli

Shows the state of the board's own WiFi network and turns it on or off.

## Example

```text
$ hostapd_cli status
state=ENABLED
error=none
detail=
ssid=duneos
channel=6
wpa=2
key_mgmt=WPA-PSK
pairwise=CCMP
num_sta=2
address=192.168.4.1
owner=100
seq=3
```

Two devices are connected (`num_sta`) to the network `duneos`. The access point itself is run by
[hostapd](../../hostapd/README.md), which must be running.

## Usage

```text
hostapd_cli [-i ap0] status | all_sta | enable | disable | reload
```

| Command | What it does |
| --- | --- |
| `status` | Prints the state, one `key=value` per line. The keys are explained in [hostapd](../../hostapd/README.md#the-state-file) |
| `all_sta` | Prints the hardware address of each connected device, then `ip=` with its address when it is known |
| `enable` | Starts the network from the configuration file |
| `disable` | Stops the network. `hostapd` keeps running |
| `reload` | Reads the configuration file again. The network restarts only when something changed. A file with a mistake leaves the running network as it was |

`-i` accepts `ap0` only: it is the one access point interface.

## When it fails

`enable`, `disable` and `reload` wait up to 10 seconds for an answer. They print `OK` and end with
status 0, or say what went wrong and end with status 1:

- `error=` names the error, and `detail=` the line of the file that was refused;
- `owner=` is the process that already holds the access point, when another app does;
- `hostapd_cli: hostapd not running` means the service has to be started first, with `hostapd &`.

`status` also ends with status 1 when the state carries an error. The passphrase is never printed.
