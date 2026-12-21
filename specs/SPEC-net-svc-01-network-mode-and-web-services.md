Status: PROPOSED
Blocking questions: none
Priority: 3
Files scope: specs/SPEC-net-svc-01-network-mode-and-web-services.md, apps/system/netd/**, apps/system/ap_daemon/**, apps/system/bin/ap/**, apps/system/bin/wget/**, apps/user/web_hello/**, apps/user/ap_smoke/**, apps/user/settings/**, sdk/net/**, profiles/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_netd*.c, tests/host/test_ap_daemon*.c, tests/host/test_ap_cli*.c, tests/host/test_httpc.c, tests/host/test_httpd.c, tests/host/test_settings_model.c, tests/host/stubs/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, project/legacy-audit.md, .knowledge/**
Depends on: NET-CORE-01. The M5Stack Core variant of AC24 needs M5CORE-01 on main. The Ethernet scenarios (AC27) need NET-CORE-02 and a kincony-A16 on the bench.
Delivered when: the verifier approves AC1-AC21. Before merge, AC22 (STA run), AC23 (AP run with the CardPuter as AP), AC25 (STA+AP run) and AC26 (daemon kill loop and RAM) pass on the CardPuter (USB 3-2) and the T-Embed (USB 3-4). The M5Stack Core variant of the AP run (AC24, `/dev/ttyUSB0`), the Ethernet scenarios (AC27) and the owner's WPA2 phone session (AC28) may be pending at merge, listed in ROADMAP §6 "Pending board runs".

Not in scope: every bspgen-generated file, `dependencies.lock`, `boards/**`, `kernel/**`, `arch/**`, `libdune/**`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `third_party/**`.

# SPEC — NET-SVC-01: network policy in userspace — netd, the AP daemon, and apps that serve the network whatever the link

## Context
- **Owner's questions on WIFI-AP-01.**
- What happens with several apps?
- Why does an app start the AP and its own web server?
- Does an app have to be rewritten when the board joins a network as a station instead of hosting one?
- **Owner direction (2026-12-20).**
- Follow the Linux split: a supplicant for the station link (`wifi_daemon` today), a hostapd-like daemon for the AP, and a declarative interfaces config. Each is an ordinary service from `init.yaml`, configured in `/etc` with an override in `/data`, and controllable from the shell and the settings app.
- Any combination is configuration, not code: STA only, AP only, STA+AP, Ethernet only, Ethernet uplink + WiFi AP, and later a modem uplink.
- No web daemon is mandatory: apps bind sockets themselves. Port conflicts are `EADDRINUSE`, as on Linux.
- Exposure (which interface a service listens on) is the service's config, never a kernel default.
- The WIFI-AP-01 app API is kept and documented. The AP daemon is its normal user.
- **What exists.**
- `wifi_daemon` (permissions 4208, stack 8192) owns the station. It takes text commands over `duneos_send` (`SCAN`, `JOIN`, `DISCONNECT`, `RECONNECT`, `STATUS`). It publishes `/tmp/state/wifi` and `/tmp/net_status`, and reads known networks through `known_yaml_store_lookup` (`/data/wifi/known.yaml` first, the `/etc` seed second).
- `bin/iw` is its CLI (wpa_cli spirit).
- `libdune` provides `duneos_data_path`/`duneos_data_path_lookup` (`/data/<app>/<file>`).
- Board `/etc` files come from `boards/<board>/etc/` (`flashimg.py:552`). `logd` reads `/etc/logd/config.yaml`.
- The SDK has `sdk/net/httpd.c`: poll-driven, GET/HEAD, 2 connections, 1024 B request limit. It binds `INADDR_ANY` (`httpd.c:262`), so it already answers on every interface.
- The SDK also has `sdk/net/psk_file.c`, which reads a passphrase from a file and never logs it.
- No HTTP client exists. `tcp_client` is hard-wired to example.com.
- Settings' Network panel hands off to `wifi.dap` (`settings.c:708`). Its manifest has no `NET` bit.
- `tools/dbt/tests/test_full_profiles_ship_every_app.py` and `…_every_bin.py` require every new app and bin in the full profiles.
- **NET-CORE-01 gives this spec:**
- `wlan0`/`ap0`/`eth0` in one registry;
- `getifaddrs`;
- `SIOC*` ioctls under `NET_ADMIN`;
- per-interface methods (`none`/`dhcp`/`static`) and DHCP servers;
- metric-based default route;
- `DUNEOS_WIFI_AP_LINK_ONLY`;
- requests that survive a killed caller.
- **Lessons that apply.**
- `/tmp` state files are written once at start and then updated in place, because `/tmp` keeps its first chunk with WiFi up (ADR 034 addendum).
- App loops wait through `select` with errors handled, never a raw `select(...) <= 0` (TWDT-01).
- A bin reading `duneos_bin_args` declares `FS_READ`.

## Scope
1. **`apps/system/netd`: the interfaces daemon.**
 - Config: `/data/netd/interfaces.yaml`, else `/etc/network/interfaces.yaml`. The whole file overrides; no merge. With neither file, netd touches nothing and the kernel defaults apply.
 - One section per interface name, with keys:
   - `method`: `dhcp` | `static` | `dhcp-server` | `manual`;
   - `address`, `netmask`, `gateway` (static and dhcp-server);
   - `metric`;
   - `pool: <first>-<last>` and `router: true|false` (dhcp-server).
 - `manual` leaves the interface alone.
 - An invalid section is skipped with one dlog line naming the section and key; the other sections apply.
 - It applies a section when its interface appears or its link comes up (polling `getifaddrs` at a named interval of at most 2 s), and on `RELOAD`.
 - Commands over `duneos_send("netd", …)`: `RELOAD`, `STATUS`.
 - It publishes `/tmp/state/net`, one text line per interface: name, method, address, applied or error. The default route is reported too.
 - Manifest: `NET | NET_ADMIN | FS_READ | FS_WRITE`, `requires: {net: true}`.
2. **`apps/system/ap_daemon`: the hostapd-like link daemon for `ap0`.**
 - Config: `/data/ap_daemon/config.yaml`, else `/etc/ap_daemon/config.yaml`. Keys:
   - `enabled` (default false);
   - `ssid` (required);
   - `security`: `wpa2` (default) | `open` (an open AP exists only when written explicitly);
   - `psk_file` (default `/data/ap_daemon/psk`, read with `psk_file_read`, wiped after use);
   - `channel` (default 1);
   - `addressing`: `builtin` (default, WIFI-AP-01's 192.168.4.1/24 and pool .2-.9) | `netd` (LINK_ONLY start; `ap0` is addressed by netd's section).
 - A `psk:` key is a config error, so a passphrase never sits in a YAML file.
 - With no config file it stays down.
 - Behaviour:
   - at start it brings the AP up when `enabled: true`;
   - commands `UP` (re-read the config and start, whatever `enabled` says), `DOWN`, `RELOAD` (re-read and apply `enabled`; restart the link if a key changed), `STATUS`;
   - `-ENOMEM`/`-EIO` are retried with a backoff of 5 to 60 s;
   - `-EBUSY` (another pid owns the AP), `-ENOTSUP`, `-EINVAL` and config errors wait for a command;
   - on a stop request it stops the AP. If killed, the kernel reap stops it (owner pid).
 - It publishes `/tmp/state/ap` with these text keys:
   - `state=up|down|error`, `error=<errno name|none>`;
   - `ssid=`, `security=open|wpa2`, `channel=`;
   - `address=`, `stations=`;
   - `owner=<pid>`.

   The PSK is never written there, nor logged.
 - Manifest: `NET | FS_READ | FS_WRITE`, `requires: {wifi: true}`.
3. **`apps/system/bin/ap`: the CLI.**
 - `ap status` prints `duneos_wifi_ap_status` plus one line per station (MAC, IP), including an AP owned by an app (owner pid).
 - `ap up|down|reload` send the command and wait up to 10 s for `/tmp/state/ap` to report the result. Exit 0 on success. On failure, print the daemon's `error=` and exit 1.
 - With no daemon running: `ap: ap_daemon not running (start ap_daemon)`, exit 1.
 - No credential is ever taken on the command line.
4. **Settings.**
 - The Network panel shows an "Access point" row read from `/tmp/state/ap`: down, or up with ssid, address and station count, or error. It also shows a "Network" row per interface from `/tmp/state/net` when netd runs.
 - An action toggles the AP with `UP`/`DOWN` when `ap_daemon` runs. Otherwise the row reads "service not running".
 - The logic sits in `settings_model.c`, host-tested. The manifest gains no `NET` bit.
5. **SDK.**
 - `httpd` gains `httpd_listen_on(s, const char *listen, port)`. `listen` is NULL or `"*"` (any), a dotted IPv4 address, or an interface name resolved through `getifaddrs`.
   - With an interface name and no address yet, the listen is retried inside `httpd_poll` until one appears, and the address is re-resolved after the interface loses it.
   - A port in use returns `-EADDRINUSE`.
   - `httpd_listen` (any) is unchanged.
 - A new `sdk/net/httpc.c` + `include/duneos/httpc.h`: a minimal HTTP/1.0 GET client.
   - URL `http://host[:port]/path`; the host is a literal or resolved by `getaddrinfo`.
   - Status code, body to a caller callback, a total timeout.
   - No TLS and no redirects.
   - The pure parse/format part is separate from the socket glue.
6. **`apps/system/bin/wget`.**
 - `wget [-q] [-O -] [-T <s>] <url>` (busybox subset): the body goes to stdout.
 - Exit 0 on 2xx, 1 on any other status, 2 on a network error or timeout.
 - Manifest: `NET | FS_READ`, `requires: {net: true}`.
7. **`apps/user/web_hello`: the reference "app with a web page".**
 - It serves `GET /` (body contains `DuneOS web OK`) with the SDK httpd.
 - `--listen <spec>` (default any) and `--port <n>` (default 80).
 - It makes no `duneos_wifi_*` call and knows nothing about the link.
 - Manifest: `NET | FS_READ`, `requires: {net: true}`, icon glyph if the icon test asks for one.
8. **`ap_smoke` stays** as the example of an app that owns the AP itself through the kernel API. Its doc says it gets `-EBUSY` while `ap_daemon` holds the AP.
9. **Profiles.**
 - The new apps and bins are added where the full-profile tests require them.
 - No shipped `init.yaml` starts `netd` or `ap_daemon`. An image opts in, and its init example is in the docs.
10. **Docs.**
  - `docs/dev`: "Networking" (interfaces, services, any combination as config, examples for STA only / AP only / STA+AP / Ethernet + AP), "Serving the network from an app" (replaces the "Access point" section of `writing-an-app.md`), `ap_daemon` and `netd` config references, `wget`.
  - `docs/user`: turning the access point on, and where the passphrase file goes.
  - The ADR of NET-CORE-01 gets a "services" addendum.
  - CHANGELOG, ROADMAP row and §6 runs; WIFI-AP-01's pending AC25/AC26 rows are pointed at AC23/AC28 here.
11. **Builder rules.**
  - Never `git commit --amend`.
  - Commit before index-reading tests.
  - `docs/` is product docs.
  - No WiFi credential in any file, commit, PR, log, klog or argv; board scripts use open test APs only.
  - Never read or print `/data/wifi/known.yaml` or `/etc/wifi/known.yaml`.
  - No sound on boards.

## Acceptance criteria

### Build
- [ ] AC1 — **Builds.**
- `python3 tools/dbt.py buildall` passes.
- `netd`, `ap_daemon`, `ap`, `wget` and `web_hello` build for m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16 (or are skipped there by their `requires`).
- `symcheck` resolves every import with no `libdune` change.
- `test_bin_args_need_fs_read.py` and the full-profile tests pass.

### netd (host: `tests/host/test_netd.c`, pure config and plan units with a fake ioctl layer)
- [ ] AC2 — **Config parse.** These parse to the expected records:
- a file with `wlan0: dhcp metric 600`, `eth0: static` (address, netmask, gateway, metric 100) and `ap0: dhcp-server` (pool, router false);
- an unknown key, a bad address, a pool outside the subnet, a missing address for `static`: each skips its section with one dlog line naming section and key, and leaves the others parsed.
- [ ] AC3 — **Precedence.** With both files present the `/data` file is used. With neither, netd issues no ioctl.
- [ ] AC4 — **Apply.**
- When `ap0` appears, netd issues `SIOCSIFADDR`/`SIOCSIFNETMASK` then the DHCP-server start with the configured pool.
- When `eth0` appears with `static` and a gateway, netd issues the address ioctls plus `SIOCADDRT` default and `SIOCSIFMETRIC`.
- On `RELOAD` with an unchanged file it issues nothing; with a changed section it reapplies only that section.
- An interface absent from the file is never touched.
- [ ] AC5 — **Errors.** A fake ioctl returning `EPERM` or `EADDRINUSE` marks that interface `error` in the published state and leaves the others applied.

### ap_daemon (host: `tests/host/test_ap_daemon.c`, fake AP API, fake psk file, fake clock)
- [ ] AC6 — **Config.**
- `security` absent means wpa2. `security: open` starts with `DUNEOS_WIFI_AP_OPEN` and a NULL PSK.
- A `psk:` key is a config error and no start is made.
- The `addressing: netd` start passes `DUNEOS_WIFI_AP_LINK_ONLY`; `builtin` passes no flag.
- The `/data` file wins over `/etc`. With no file, no start.
- [ ] AC7 — **Commands.**
- `UP` starts.
- `DOWN` stops.
- `RELOAD` with `enabled: false` stops, and with a changed `ssid` stops and starts.
- `STATUS` rewrites the state file with no API change.
- A second `UP` while up makes no call.
- [ ] AC8 — **Errors and retry.**
- `-ENOMEM` at start is retried after 5 s, then 10, 20, 40, 60, 60 (fake clock).
- `-EBUSY` gives `state=error error=EBUSY owner=<pid>` and no retry until `UP`.
- A missing psk file gives `error=ENOENT` and no start.
- [ ] AC9 — **Secrets.** A full scenario with the PSK file holding `SENTINEL-PSK-not-a-secret` (start, status, reload, stop) leaves the sentinel absent from every dlog line, the state file, stdout and stderr. The buffer passed to the fake start is zero after the call.
- [ ] AC10 — **No credential in the repository.** `tools/dbt/tests/test_no_ap_psk_in_repo.py`, reading the git index, fails on:
- any file under `boards/*/etc/` or `profiles/` named `psk` or `*.psk`;
- any `ap_daemon` config in the tree with a `psk:` key.

The PR records the negative case.

### CLI, settings, SDK
- [ ] AC11 — **`ap` CLI.** The pure unit (`tests/host/test_ap_cli.c`):
- formats the status for: down; up open with 2 stations; up owned by another pid;
- maps a state file with `error=EBUSY` to exit 1 and the message;
- prints the "not running" message when the send fails.
- [ ] AC12 — **Settings model.** `test_settings_model.c` gains cases for:
- the AP row text from `/tmp/state/ap` samples (down, up, error);
- the toggle offered only when the daemon runs;
- the per-interface rows from a `/tmp/state/net` sample.
- [ ] AC13 — **httpd listen.** `test_httpd.c` gains cases for the listen spec:
- `*` and NULL bind any; `192.168.4.1` binds that address; `ap0` is resolved through a `getifaddrs` fake;
- `ap0` with no address returns pending and binds at the first poll after the fake reports one;
- a fake `bind` returning `EADDRINUSE` makes `httpd_listen_on` return `-EADDRINUSE`.
- [ ] AC14 — **httpc.** `tests/host/test_httpc.c`:
- URL parse (host, port default 80, path default `/`, rejects `https://` with `-ENOTSUP`);
- request bytes exact;
- status line and header parse, `Content-Length` and close-delimited bodies;
- input split across 1..n reads gives the same result;
- an oversized header block gives `-E2BIG`.
- [ ] AC15 — **wget.** The pure argument and exit-code unit maps 200, 404 and timeout to 0, 1 and 2.
- [ ] AC16 — **Apps don't care about the link.** A pytest on the index asserts that `apps/user/web_hello/` names no `duneos_wifi_`, `wlan0`, `ap0` or `192.168.` literal, and makes no `socket`/`bind`/`listen`/`accept` call (it goes through the SDK).
- [ ] AC17 — **Loop hygiene.** A pytest asserts that the main loops of `netd` and `ap_daemon` contain no raw `select(...) <= 0`, and that their state files are written in place after the first write.

### Profiles, docs
- [ ] AC18 — **Not auto-started.** No `boards/*/init.yaml` and no profile `init_flash`/`init_sd` names `netd` or `ap_daemon`. `dbt system check` passes for every profile.
- [ ] AC19 — **Docs.**
- The pages of Scope 10 exist and are in the `mkdocs.yml` nav.
- The networking page has one config example for each of: STA only, AP only, STA+AP, Ethernet + AP.
- `test_wiki_is_product_docs.py` passes.
- [ ] AC20 — **Records.**
- CHANGELOG `[Unreleased]`, the ROADMAP row, and §6 rows for AC22-AC28.
- The WIFI-AP-01 §6 rows point to the AC that replaces them.
- `dbt port-inventory --check` passes.
- The CI `FLOOR` is raised by the new pytest count.
- [ ] AC21 — **Host suite.** `make -C tests/host test` passes with the new suites registered and their binaries in `.gitignore`.

### Board runs (headless, checked-in `tests/board/*.yaml`, no PSK, open test APs only)
- [ ] AC22 — **STA only.**
- On the T-Embed (3-4), wifi_daemon joins its existing known network. `netd` runs with `wlan0: method: dhcp` written to `/data/netd/interfaces.yaml` by the script.
- `ifconfig` shows `wlan0` with an address and `default via … dev wlan0`.
- `web_hello` (any, port 80) runs.
- From the CardPuter (3-2), on the same network through its own known network, `wget -q -O - http://<T-Embed wlan0 address>/` prints `DuneOS web OK` and exits 0.
- A second `web_hello` on port 80 exits with a message naming `EADDRINUSE`.
- [ ] AC23 — **AP only, CardPuter as AP.**
1. The CardPuter writes an `ap_daemon` config (`ssid: duneos-ap-test`, `security: open`, `enabled: true`) to `/data/ap_daemon/config.yaml` and starts `ap_daemon` and `web_hello`. `ap status` shows up.
2. On the T-Embed:
   - `iw scan` lists the SSID;
   - `iw join duneos-ap-test` gets an address in .2-.9;
   - `ping -c 3 192.168.4.1` gets 3 replies;
   - `wget -q -O - http://192.168.4.1/` prints `DuneOS web OK`.
3. Back on the CardPuter:
   - `ap status` lists the T-Embed's MAC and IP;
   - after `stop web_hello`, `ap status` is still up;
   - after `ap down`, the SSID is gone from the T-Embed's next scan within 10 s;
   - `ap up` brings it back;
   - `stop ap_daemon` takes it down.
4. The PR records `free` (internal, largest block) on the CardPuter: idle; `ap_daemon` running; AP up with one station after one page.
- [ ] AC24 — **AP only, M5Stack Core as AP** (`/dev/ttyUSB0`, once M5CORE-01 is on main; pending in §6 otherwise). Same steps and RAM record as AC23, with the Core as AP and the T-Embed as station.
- [ ] AC25 — **STA+AP on one board.**
1. Set up the T-Embed:
   - wifi_daemon on its known network;
   - `ap_daemon` with an open test AP and `addressing: netd`;
   - `netd` with `ap0: dhcp-server` (192.168.5.1/24, pool .2-.9), so the address comes from netd, not the builtin default;
   - `web_hello` (any, port 80) and a second `web_hello --listen ap0 --port 8080`.
2. `ifconfig` lists `wlan0` and `ap0`, both with addresses, with `default via … dev wlan0`.
3. The CardPuter joins the test AP:
   - `wget http://192.168.5.1/` and `http://192.168.5.1:8080/` both succeed.
4. The CardPuter then reconnects to its known network:
   - `wget http://<T-Embed wlan0>/` succeeds;
   - `wget http://<T-Embed wlan0>:8080/` exits 2 (connection refused).
5. With the AP up, the T-Embed's `ping -c 3 <wlan0 gateway>` gets 3 replies.
6. The run notes whether the T-Embed's AP stations dropped during wifi_daemon's scans.
- [ ] AC26 — **Daemon kill loop.** On the CardPuter, 20 × (`start ap_daemon` with an enabled open config, then immediately `kill ap_daemon`). Afterwards:
- no reboot;
- `klog` has no alert;
- `ap up` after `start ap_daemon` succeeds;
- internal `free` is within 1 KiB of the value before the loop.
- [ ] AC27 — **Ethernet** (kincony-A16, after NET-CORE-02, pending in §6 while the board is not on the bench).
- `eth0: dhcp metric 100` and `wlan0: dhcp metric 600`: `ifconfig` shows the default via `eth0`.
- Pulling the cable moves it to `wlan0`.
- `eth0` uplink + `ap_daemon` AP: a station reaches `web_hello` on the AP address.
- [ ] AC28 — **Owner session (human, may be pending).**
- The owner writes `/data/ap_daemon/psk` from the PC (MTP or SD) and sets `security: wpa2`.
- A phone (mobile data on) joins, shows WPA2 and loads `web_hello`.
- `klog` piped on the PC through `grep -c -F -f <owner's local psk file>` prints 0.
- The PSK is never displayed.

## Out of scope
- A web daemon, portal or reverse proxy (`webd`): a later optional service, see Q9.
- mDNS (`<board>.local`): a follow-up, see Q10.
- Forwarding or NAT between interfaces. The netd config format leaves room for a `forward:` key later.
- Changing a passphrase on the device (text entry), WPA3, hidden SSIDs.
- Any kernel or ABI change (NET-CORE-01 carries them).
- `wifi_daemon` and `iw`.
- `ifconfig`/`route` setting forms.
- PPP or USB networking daemons.
- The bala page (BALA-02, a `web_hello`-style app).

## Risks
- **RAM on no-PSRAM boards.** Estimates to confirm in AC23/AC26:
- each daemon is resident: ~4-6 KiB stack, a few KiB of code in the exec pool, under 1 KiB of data — roughly 8-12 KiB each;
- on top of ~45 KiB for WiFi + lwIP and the measured AP cost.

On the CardPuter, `ap_daemon` with `addressing: builtin` needs no `netd`, and an app may still own the AP itself (zero daemon cost). The docs say so.
- **Channel coupling.** In STA+AP the AP follows the station's channel, and wifi_daemon's reconnect scans (backoff up to 60 s when no known network is in range) can drop AP stations. AC25 records it. A wifi_daemon option is a follow-up if it shows.
- **IPC authority.** Any app can send `UP`/`DOWN` to `ap_daemon` and `RELOAD` to `netd`, as with `wifi_daemon` today. No command carries a credential or a config value, so the config files stay the authority. Sender checks are a follow-up.
- **Bind before address.** lwIP's behaviour when binding an address not yet on any interface was not verified. `httpd_listen_on` therefore resolves and retries rather than binding early (AC13).
- **The station board's known networks.** `iw join duneos-ap-test` stores an open entry in the T-Embed's or CardPuter's known networks. The owner removes it; scripts never read or print the file.

## Open questions (defaults taken)
- Q1 — One daemon for the AP link, its addressing and DHCP (hostapd + dnsmasq in one), or the Linux split?
Default: the split. `ap_daemon` is the link only, `netd` does addressing. `addressing: builtin` keeps a one-daemon setup for RAM-tight boards.
- Q2 — Names.
Default: `netd`, `ap_daemon`, `ap` (matching `wifi_daemon`/`iw`). Not `hostapd`: the config is YAML, not hostapd.conf, and the name should not promise that format.
- Q3 — Config location and precedence.
Default: `/data/<daemon>/…` overrides `/etc/…` as a whole file, as `known_yaml` does. No file ships in any image: the absence of a file means no AP and kernel default addressing.
- Q4 — Passphrase storage.
Default: `/data/ap_daemon/psk` through `psk_file`, written from the PC. A `psk:` key is refused. On-device entry is a follow-up.
- Q5 — Auto-start.
Default: none in shipped profiles (RAM). An image opts in through its `init.yaml`, with `restart: always` advised for `ap_daemon`.
- Q6 — The WIFI-AP-01 app API.
Default: kept unchanged and documented as "an app may own the AP itself". `ap_daemon` is its normal user, the two get `-EBUSY` from each other, and the reap semantics stay.
- Q7 — Where "which service binds where" lives.
Default: in each service's own config or arguments (`--listen ap0`), resolved by the SDK, like a Linux server's listen directive. netd does not manage services, and there is no per-interface firewall (a follow-up).
- Q8 — HTTP client for the board runs.
Default: `sdk/net/httpc.c` plus a busybox-subset `wget` bin. Nothing exists, and `tcp_client` is hard-wired.
- Q9 — webd.
Default: not in this spec. Compared for a later optional service:
- (a) a loopback proxy: a second TCP hop, about 2 extra sockets of the 8 `CONFIG_LWIP_MAX_SOCKETS` and ~2.9 KiB of send buffer per proxied connection;
- (b) IPC forwarding over mailboxes: bounded messages, no second hop, but an SDK request/response protocol to freeze;
- (c) a listing page: trivial.

(b) is the likely pick when a portal is wanted.
- Q10 — mDNS.
Default: a follow-up. ESP-IDF's mdns component costs several KiB of RAM plus a task (not measured). It is optional discovery, not needed for the owner's use cases.
- Q11 — Settings scope.
Default: status rows plus the AP on/off toggle. No config editing on the device.
- Q12 — netd reacting to interface changes.
Default: polling `getifaddrs` at an interval of at most 2 s (netlink-like events are a kernel follow-up).
