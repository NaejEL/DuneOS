# Access point and HTTP server

Opens a WiFi network of the app's own and serves a page on it.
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

- `httpd_listen(&s, port)` listens on every address. `httpd_listen_on(&s, listen, port)` takes
  `NULL`, `"*"`, a dotted address or an interface name such as `"ap0"` (see
  [Serving the network from an app](../../docs/dev/serving-the-network.md)); a port in use gives
  `-EADDRINUSE`.
- It does not own a task: the app calls `httpd_poll(timeout_ms)` from its own
  loop, so a control loop keeps running.
- `GET` and `HEAD` only (`405` otherwise). A request over 1024 bytes gets `431`,
  a malformed one `400`, an unknown path `404`, a stalled one `408` after 5 s.
- At most 2 connections and 8 routes. It allocates nothing.
- `httpd_poll` returns a negative errno when its `select` fails, for example
  `-EINTR` when the app is asked to stop. Leave the loop on `-EINTR`; on any
  other error wait out the interval yourself so the loop does not spin.

`apps/user/ap_smoke` is a complete example.

## Waiting together with other work

`httpd_poll` blocks in its own `select`. An app with another descriptor to wait on (an input
device, a timer fd) uses the shared wait instead:

```c
fd_set rd, wr;
FD_ZERO(&rd); FD_ZERO(&wr);
int maxfd = input_fd;
FD_SET(input_fd, &rd);
httpd_fd_set(&s, &rd, &wr, &maxfd);
/* wait on rd with the app's own select, 100 ms, or 5 ms while httpd_busy(&s) */
httpd_service(&s, &rd, &wr);
```

`httpd_fd_set` adds the listener and the open connections to the sets, `httpd_service`
accepts, reads and answers whatever is ready and returns the number of requests it answered
(or `-EBADF` without a listener), and `httpd_busy` says a file is still being sent. A
response being streamed is pumped on every `httpd_service` call, whether or not the write
set says its socket is ready, so the loop's wait should be short (5 ms) while `httpd_busy`.
`httpd_poll` is the same three calls around its own `select`.

## Files

A handler answers with a file by calling `httpd_file_response(resp, path)`. The server
opens it after the handler returns, sends its size as `Content-Length` and streams it in
`HTTPD_FILE_CHUNK` (512 B) pieces, so a page of any size costs the same RAM, held in the
connection record (it shares its storage with the request buffer). A file that cannot be opened
is answered `404`. The path must stay valid until the response is sent, so keep it in a static
buffer. The content type follows the extension (`.html .js .css .svg .json .png`).
A page that ships with an app is a `data:` entry of its manifest, found with
`DUNEOS_SHARE_PATH`; it is never compiled into the app.

## The drive-remote unit

`$SDK/net/drive_remote.c` (`<duneos/drive_remote.h>`) is the pure half of a remote-control
endpoint: no sockets and no allocation, with a caller-supplied clock, so it runs under the
host test suite.

- A token of 8 characters from an alphabet without look-alikes, made from 8 random bytes
  (`getentropy`).
- `drive_remote_command(d, now_ms, query, actions, n)` parses `k` (token), `s` and `t`
  (speed and turn, -1 to 1), `q` (a sequence number that must grow), `c` (a client name of
  up to 16 letters or digits) and an optional `a=<action>` from the list the app gives.
  It answers a status (`200`, `400`, `403`, `409` when another client holds the 2 s lease,
  `429` during a lockout), whether to post the command, and which action to start.
- Five bad tokens in 10 s lock every client out for 10 s, the right token included. `drive_remote_status` reads the state
  without taking the lease; `drive_remote_expired` says the driver went silent;
  `drive_remote_end` closes a session and returns the one zero command to post.

`apps/user/bala/bala_remote.c` wires it to four routes (`/` the page, `/c` command,
`/s` status, `/a` the action names), and `sdk/net/www/drive_remote.html` is a generic page that
polls `/s` every 500 ms (2 Hz) while nothing is held, and sends `/c` at 10 Hz while a control is
held, one request in flight at a time.

## A client

`$SDK/net/httpc.c` (`<duneos/httpc.h>`) is a minimal HTTP/1.0 `GET` client:
`httpc_get(url, timeout_ms, body_fn, ctx, &status)` connects without blocking, sends the
request, hands the body to a callback as it arrives and bounds the whole call by
`timeout_ms`. No TLS, redirect or keep-alive. `apps/user/test_bala_remote` is an example, and
`getentropy(buf, len)` (up to 256 bytes) is the kernel call that supplies the token.
