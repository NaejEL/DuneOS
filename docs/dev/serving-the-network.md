# Serving the network from an app

An app that serves pages should not care which link carries them. On DuneOS a server
listens on a port of the TCP/IP stack, and which interface a client reaches it through
is decided by configuration: the [network services](networking.md) address the interfaces
and run the access point, the app just listens.

## Listen, do not own the link

Declare `NET`, include `<duneos/httpd.h>` and listen:

```c
httpd_t srv;
httpd_init(&srv);
httpd_route(&srv, "/", on_root, NULL);
int rc = httpd_listen_on(&srv, listen, port);   /* listen: NULL, "*", "192.168.4.1" or "ap0" */
```

- `NULL` or `"*"` listens on every address, so the app answers on `wlan0`, `ap0`, `eth0`
  and whatever comes next. `httpd_listen(&srv, port)` is the same thing.
- A dotted address binds that address only.
- An interface name is resolved through `getifaddrs()`. While the interface has no address
  `httpd_listen_on()` returns 0 and `httpd_poll()` binds at the first poll after one
  appears; if the address is lost or changes, it binds again to the new one.
- A port already in use gives `-EADDRINUSE`, as on Linux: two servers cannot share
  `0.0.0.0:80`. Nothing in DuneOS owns port 80; the first server to ask gets it.
- `httpd_parse_port_arg()` parses `-p [<addr>|<ifname>:]<port>`, the form BusyBox `httpd`
  takes. The [`web_hello`](../../apps/user/web_hello/README.md) example app uses it and names no WiFi function, interface or
  address in its code, so the same binary serves on a station, an access point or both.

## Getting a page

[`wget`](../../apps/system/bin/wget/README.md) is the command. An app uses
`<duneos/httpc.h>`: `httpc_get(url, timeout_ms, body_fn, ctx, &status)` for an
`http://host[:port]/path` URL (no TLS, no redirect).

## Owning the access point yourself

An app can still open a WiFi network of its own with `duneos_wifi_ap_start()`; it is how
`ap_smoke` works and what the services use underneath. One app owns the access point at a
time: `-EBUSY` goes to the next caller, whether that is another app or `hostapd`, and the
kernel stops the network when its owner ends. If you only need a network to exist, write a
[hostapd.conf](../../apps/system/hostapd/README.md) instead and let your app listen.

Declare `NET` and `requires: {wifi: true}`, include `<duneos/wifi.h>`, and use four calls:

- `duneos_wifi_ap_start(ssid, psk, channel, flags)` opens the network,
  `duneos_wifi_ap_stop()` closes it, `duneos_wifi_ap_status()` reports it and
  `duneos_wifi_ap_clients()` lists the stations (up to 4).
- By default the network is 192.168.4.1/24 and a DHCP server leases 192.168.4.2 to .9. It offers no router and no DNS server and never
  becomes the default route, so a station connection keeps working beside it. With
  `DUNEOS_WIFI_AP_LINK_ONLY` the call brings the link up and leaves the address and the
  DHCP server to `ifup` and `dnsmasq`.
- A network without a passphrase must be asked for: pass `DUNEOS_WIFI_AP_OPEN` with a
  `NULL` passphrase. A passphrase of 8 to 63 characters gives WPA2.
- Never take the passphrase from the command line, which a shell echoes and `ps` prints.
  Read it from a file with `psk_file_read()` from `$SDK/net/psk_file.c` (list it in
  `sources:` and declare `FS_READ`).
- On a board whose WiFi runs on a companion chip there is no access point mode:
  `duneos_wifi_ap_start()` returns `-ENOTSUP`.

### Security request

The three security fields sit in `flags`, next to `DUNEOS_WIFI_AP_OPEN` and
`DUNEOS_WIFI_AP_LINK_ONLY` (kernel ABI 21). Flags of 0 behave as they always did: WPA2-PSK
with the radio's default ciphers.

| Field | Values |
| --- | --- |
| Key management, `DUNEOS_WIFI_AP_KM_*` | `WPA` (WPA1), `WPA2`, `WPA_WPA2` (mixed), `SAE` (WPA3), `WPA2_SAE` (transition) |
| Pairwise cipher, `DUNEOS_WIFI_AP_CIPHER_*` | `TKIP`, `CCMP`, `TKIP_CCMP`, `GCMP`, `GCMP256` |
| Protected management frames, `DUNEOS_WIFI_AP_PMF_*` | `CAPABLE`, `REQUIRED` |

- `-EINVAL` for a combination that cannot exist: TKIP with SAE, SAE without PMF required,
  PMF required with the transition mode, GCMP with WPA1, a security field with `OPEN`.
- `-ENOTSUP` for a mode this radio or build cannot do: SAE without the build's soft-AP SAE
  support, GCMP on a chip without GCMP (the plain ESP32), any access point on a companion
  chip.
- `duneos_wifi_ap_status()` reports the key management and cipher in `key_mgmt` and
  `cipher` (the same numbers as the flag fields, shifted down). The struct keeps its size.

`hostapd` builds this request from `hostapd.conf` (`wpa`, `wpa_key_mgmt`, `wpa_pairwise`,
`rsn_pairwise`, `ieee80211w`); an app rarely needs to.
