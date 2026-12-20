# Access point and HTTP server

An app can open its own WiFi network and serve a page on it, next to a normal
station connection. This page covers the four kernel calls, the network they
create, and the two SDK sources an app links to answer HTTP.

## The access point

Declare the `NET` permission and `requires: {wifi: true}`, then include
`<duneos/wifi.h>`.

| Call | What it does |
| --- | --- |
| `duneos_wifi_ap_start(ssid, psk, channel, flags)` | Opens the network. `psk` is 8 to 63 characters, or `NULL` with `DUNEOS_WIFI_AP_OPEN` for an open network. `channel` is 1 to 13, 0 picks 1. |
| `duneos_wifi_ap_stop()` | Closes it. Returns 0 when it is already down. |
| `duneos_wifi_ap_status(&st)` | Fills a `duneos_wifi_ap_status_t`: owner pid, SSID, address, netmask, channel in use, station count. |
| `duneos_wifi_ap_clients(out, max)` | Lists up to 4 stations with their MAC and leased address. |

Every call returns 0 or a negative errno. `-EBUSY` means another app owns the
access point, `-EPERM` that you are not the owner, `-ENOMEM` that internal RAM is
too low to bring the radio up, `-EADDRINUSE` that the station connection
already uses 192.168.4.0/24, and `-ENOTSUP` that the board's WiFi has no
access point mode (the ESP32-C6 companion boards).

- The network is 192.168.4.1/24. A DHCP server hands out 192.168.4.2 to .9 to
  at most 4 stations. It offers no router and no DNS server.
- The access point is never the default route: the station connection keeps it.
- One app owns the access point. It stops when that app ends.
- The passphrase is kept in RAM only. Read it from a file with
  `psk_file_read()` (`$SDK/net/psk_file.c`), never from the command line.

## The HTTP server

`$SDK/net/httpd.c` is a small server for status pages and settings forms. List
it in the manifest `sources:` and include `<duneos/httpd.h>`.

```c
httpd_t s;
httpd_init(&s);
httpd_route(&s, "/", on_root, NULL);
httpd_listen(&s, 80);
for (;;) {
    int rc = httpd_poll(&s, 200);
    if (rc == -EINTR) break;
    if (rc < 0) usleep(200 * 1000);
}
```

- It does not own a task: the app calls `httpd_poll(timeout_ms)` from its own
  loop, so a control loop keeps running.
- `GET` and `HEAD` only (`405` otherwise). A request over 1024 bytes gets `431`,
  a malformed one `400`, an unknown path `404`, a stalled one `408` after 5 s.
- At most 2 connections and 8 routes. It allocates nothing.
- `httpd_poll` returns a negative errno when its `select` fails, for example
  `-EINTR` when the app is asked to stop. Leave the loop on `-EINTR`; on any
  other error wait out the interval yourself so the loop does not spin.

`apps/user/ap_smoke` is a complete example.
