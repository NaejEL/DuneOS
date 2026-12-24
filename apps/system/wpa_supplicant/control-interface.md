# The control interface of wpa_supplicant

How an app asks [wpa_supplicant](README.md) to scan, join or save a network. You do not need this to use WiFi:
[`wpa_cli`](../bin/wpa_cli/README.md) sends any of these requests from the shell.

An app in C calls `wpa_client_request()` of `<duneos/wpa_client.h>`, with the requests of Linux's
wpa_supplicant:

```c
char reply[WPA_REPLY_MAX + 1];
if (wpa_client_request("STATUS", reply, sizeof reply, 5000) == 0)
    show(reply);
```

It returns `-ENOENT` when the service does not run and `-ETIMEDOUT` when it does not answer in time.

## Requests

The names are in capitals. The answer is `OK`, `FAIL`, a number, or a table as on Linux, and `UNKNOWN COMMAND` for
a name it does not know.

| Request | Answer |
| --- | --- |
| `PING` | `PONG` |
| `STATUS` | `ssid=` and `id=` when there is a network, `mode=station`, `wpa_state=` (`COMPLETED`, `ASSOCIATING` or `DISCONNECTED`), and `ip_address=` when connected |
| `SCAN` | `OK`, `FAIL-BUSY` when the radio is busy, else `FAIL` |
| `SCAN_RESULTS` | The header `bssid / frequency / signal level / flags / ssid`, then one line per access point, with tabs. It scans by itself |
| `DUNEOS_SURVEY_PASSIVE` | The same, listening only. It has no counterpart on Linux, where `iw dev wlan0 scan passive` does it |
| `LIST_NETWORKS` | The header `network id / ssid / bssid / flags`, then one line per network, with `[CURRENT]` and `[DISABLED]` |
| `ADD_NETWORK` | The new number, or `FAIL` when the 16 places are taken |
| `SET_NETWORK ID NAME VALUE` | `OK`, or `FAIL` for an unknown number, name or value |
| `GET_NETWORK ID NAME` | The value. `FAIL` for `psk`, which is never read back |
| `SELECT_NETWORK ID` | `OK` when connected, else `FAIL` |
| `ENABLE_NETWORK ID`, `DISABLE_NETWORK ID`, `REMOVE_NETWORK ID` | `OK` or `FAIL` |
| `SAVE_CONFIG` | `OK`, or `FAIL` when nothing was written |
| `DISCONNECT`, `RECONNECT` | `OK` |

`SET_NETWORK` takes the names of the
[configuration file](README.md#the-configuration-file), with the text values between double quotes, and one more:
`duneos_temp`. A network with `duneos_temp` at 1 is never saved and is forgotten when the link is lost.

## How it travels

1. A request of up to 59 bytes is sent to the service with `duneos_send`. A longer one, such as a password, is
   written to `/run/wpa_req` and only the word `CTRL` is sent. The service erases the file once it has read it.
2. The answer goes to `/run/wpa_reply`: one byte that changes with each answer, then the text, 2800 bytes at most.
   The client waits for that byte to change.

`SAVE_CONFIG` starts a small program, [wpa_migrate](../wpa_migrate/README.md), to write the file, so that the
service does not carry that code in memory. The list goes to it through `/run/wpa_save`, which holds the passwords
until it is wiped, as soon as the program ends. When there is no memory for that program the answer is `FAIL` and
the old file is untouched.
