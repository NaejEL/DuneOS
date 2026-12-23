Status: DELIVERED
Blocking questions: none
Priority: 3
Files scope: project/roadmap/**, specs/SPEC-net-svc-01-network-mode-and-web-services.md, apps/system/hostapd/**, apps/system/dnsmasq/**, apps/system/networking/**, apps/system/bin/hostapd_cli/**, apps/system/bin/ifup/**, apps/system/bin/ifdown/**, apps/system/bin/wget/**, apps/user/web_hello/**, apps/user/ap_smoke/**, apps/user/settings/**, sdk/net/**, kernel/duneos_kernel/include/duneos/wifi.h, kernel/duneos_kernel/include/duneos/hal_wifi.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/src/drivers/net/drv_wifi.c, kernel/duneos_kernel/src/drivers/net/wifi_ap*.c, kernel/duneos_kernel/src/symbols.c, arch/xtensa_esp32s3/hal/hal_wifi.c, arch/xtensa_esp32s3/hal/hal_wifi_hosted.c, profiles/**, tests/host/Makefile, tests/host/.gitignore, tests/host/test_hostapd*.c, tests/host/test_dnsmasq*.c, tests/host/test_ifupdown*.c, tests/host/test_networking*.c, tests/host/test_hostapd_cli*.c, tests/host/test_ap_auth*.c, tests/host/test_wifi_ap*.c, tests/host/test_drv_wifi.c, tests/host/test_wifi_hosted.c, tests/host/test_httpd_sock.c, kernel/duneos_kernel/sources.cmake, tests/host/test_httpc.c, tests/host/test_httpd.c, tests/host/test_wget*.c, tests/host/test_settings_model.c, tests/host/stubs/**, tests/board/**, tools/dbt/tests/**, .github/workflows/ci.yml, docs/**, mkdocs.yml, ROADMAP.md, CHANGELOG.md, CLAUDE.md, project/port-inventory.md, project/legacy-audit.md, .knowledge/**
Depends on:
- NET-CORE-01, which is on main: the `wlan0`/`ap0`/`lo` registry, `getifaddrs`, `SIOC*`/`DUNEOS_SIOC*` under `NET_ADMIN`, `DUNEOS_WIFI_AP_LINK_ONLY`, and ADR 079.
- ADR 083, which is on `factory/adr-083-linux-userland`. It is cited here and must reach main no later than this spec does.

Delivered when:
- The verifier approves AC1-AC29.
- Before merge, AC30-AC34 pass on the CardPuter (USB 3-2) and the T-Embed (USB 3-4), run by the orchestrator. LEG-37 requires this, because the kernel and HAL change below alters what both boards link.
- AC35 (the owner's Settings, WPA2/WPA3 and phone session) may still be pending at merge, listed in ROADMAP §6 "Pending board runs".

Not in scope: every bspgen-generated file, `dependencies.lock` (never committed, never restored), `boards/**`, `libdune/**`, `lib/**`, `sdk/ui/**`, `third_party/**`, `apps/system/wifi_daemon/**`, `apps/system/bin/iw/**`, `apps/system/bin/ifconfig/**`, and every `kernel/**` and `arch/**` file not listed in Files scope.

# SPEC — NET-SVC-01: the access point, interface addressing and DHCP as Linux services (hostapd, ifupdown, dnsmasq), and apps that serve the network whatever the link

## Context
- **Owner's questions on WIFI-AP-01.** What happens with several apps? Why does an app start the AP and its own web server? Does an app have to be rewritten when the board is a station instead of an AP?
- **Owner direction (2026-12-20).** Follow the Linux split; any link combination is configuration; no mandatory web daemon (`EADDRINUSE` as on Linux); exposure is the service's config; the WIFI-AP-01 app API stays.
- **Owner decisions (2026-12-22).** They override the earlier draft's Q1-Q4 and Q11, and the first rewrite's Q2/Q4/Q8.
  1. Linux names and formats, nothing invented. This is now [ADR 083](../docs/adr/083-linux-userland-names-and-formats.md):
     - commands take their BusyBox name and flags;
     - daemons take the Linux daemon's name and its config path and format, as a documented subset;
     - a key outside the subset is refused by name;
     - `/data/<daemon>/` overrides `/etc`;
     - configuration must be possible on the device;
     - every name with no Linux counterpart carries a written reason (the table below).
  2. An AP can be created on the device: by writing `hostapd.conf` with `edit` or `echo >`, and from Settings (SSID and passphrase typed on the device, then on/off). The passphrase lives in `hostapd.conf`.
  3. Nothing auto-starts in shipped profiles. The app-owned AP API stays. `wget` and `sdk/net/httpc` are used for the board runs. mDNS, webd, firewall and Ethernet are deferred.
  4. hostapd's security keys follow hostapd:
     - `wpa=1`, `2` and `3` are all accepted;
     - `wpa_pairwise`/`rsn_pairwise` take the values the radio supports;
     - a `wpa_passphrase` with `wpa` absent or `0` gives an open AP, as on Linux;
     - SAE is accepted if the radio supports it;
     - if the kernel AP API cannot express this, the kernel, the HAL and an ABI bump are in scope.
  5. Interface addressing comes from Debian ifupdown's `/etc/network/interfaces` (overridden by `/data/network/interfaces`), with the `ifup`/`ifdown` bins. dnsmasq serves DHCP only on an interface that ifupdown addressed.
  6. Built-in AP addressing when nothing else addresses `ap0` (first-rewrite Q1) is accepted.
  7. Passphrase readability as stated below is accepted, with the follow-up "per-path / group permission model for /data secrets".
- **ADR consistency.**
  - ADR 083 governs names and formats. ADR 019 is not amended.
  - ADR 079 keeps mechanism in the kernel and policy in userspace. hostapd, ifupdown and dnsmasq are policy over the AP API and the ioctls; the only kernel change is the AP security request.
  - ADR 079's addendum on administrative down covers `ifdown wlan0` and its effect on wifi_daemon.
  - ADR 044 applies: text verbs over `duneos_send`, `/tmp/state/<name>`, and secrets only by file reference.
  - ADR 052: `/data` is internal LittleFS and outside the MTP store.
- **What exists on origin/main.**
  - **AP API.** `duneos_wifi_ap_start(ssid, psk, channel, flags)` takes only `DUNEOS_WIFI_AP_OPEN` and `DUNEOS_WIFI_AP_LINK_ONLY` (`wifi.h:133-172`). `hal_wifi_start_ap(ssid, psk, channel)` sets `WIFI_AUTH_WPA2_PSK` or `WIFI_AUTH_OPEN` and leaves `pairwise_cipher` at 0, which ESP-IDF treats as TKIP+CCMP (`hal_wifi.c:262-290`). The API therefore cannot express WPA1, mixed mode, SAE, a cipher or PMF.
  - **What the radio supports.** ESP-IDF v6.0.1 soft-AP supports `WIFI_AUTH_WPA_PSK`, `WPA2_PSK`, `WPA_WPA2_PSK`, `WPA3_PSK` and `WPA2_WPA3_PSK`. SAE soft-AP needs `CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT`, which defaults to y and is set in the CardPuter's built sdkconfig. The soft-AP pairwise ciphers are TKIP, CCMP, TKIP+CCMP, GCMP and GCMP-256, and GCMP needs `SOC_WIFI_GCMP_SUPPORT` (set for esp32s3, absent for esp32). `hal_wifi_hosted.c` (Guition) returns `-ENOTSUP` for any AP. WEP is not a soft-AP mode.
  - **ABI and status.** `DUNEOS_ABI_VERSION` is 16. `duneos_wifi_ap_status_t` has `open` plus `reserved[3]`.
  - **netdev.** It registers an interface once per boot (a re-register gives `-EEXIST`). A detached interface keeps its slot, method, address and administrator gateway (`netdev.c:659-700`, `:810`). `ap0` and `wlan0` appear at WiFi init.
  - **Boot services.** `init.yaml` entries take `path`, `restart` and `after`, and no arguments (`init.c:80-143`).
  - **Apps and SDK.**
    - The shell has `echo`, `>` and `>>`; `mkdir` and `edit` exist.
    - Settings has permissions 869 (FS_WRITE) and heap 12288.
    - `sdk/ui/ui_text_entry.c` exists.
    - `sdk/net/httpd.c` binds `INADDR_ANY`, and there is no HTTP client.
    - `duneos_supervisor_start_by_name()` is what `bin/start` uses.
- **Who can read the passphrase.** FS permissions are per bit, not per path (ADR 046/047, `fs_perm.c`), and ADR 011 says a loaded app has full privilege. So:
  - `/data/hostapd/hostapd.conf` is readable by every app whose manifest has `FS_READ` (bit 32), for example `cat`, `grep`, `edit`, the shells, Settings and hostapd, and writable by every app with `FS_WRITE`;
  - it is not readable from a PC over MTP (ADR 052), and it is never on the SD;
  - this is the same exposure as `/data/wifi/known.yaml`.
- **Names and their Linux counterparts (ADR 083 §4).**

  | Added | Linux counterpart / reason |
  | --- | --- |
  | `hostapd`, `/etc/hostapd/hostapd.conf` | hostapd, subset |
  | `hostapd_cli` | hostapd_cli, subset; adds an `ip=` line to `all_sta` |
  | `dnsmasq`, `/etc/dnsmasq.conf` | dnsmasq DHCP subset. The override is `/data/dnsmasq/dnsmasq.conf`. The `/etc` path breaks ADR 044's `/etc/<name>/` seed layout because Linux puts it there |
  | `/etc/network/interfaces`, `ifup`, `ifdown` | Debian ifupdown / BusyBox, subset |
  | `networking` (service) | Debian's `networking.service`, which runs `ifup -a`, merged with udev's `allow-hotplug` handling. DuneOS has no udev, and `init.yaml` cannot pass `-a`, so one service does both |
  | `wget` | BusyBox wget subset |
  | `web_hello` | none: an example app, not a server tool. `httpd` would promise BusyBox httpd |
  | `/tmp/state/hostapd`, `/tmp/state/dnsmasq` | ADR 044 state files; Linux has a ctrl socket and leases file instead |
  | `/tmp/state/ifstate` | Debian `/run/network/ifstate`, same line format. DuneOS has no `/run` |
- **Lessons that apply.**
  - `/tmp` state files are written once and then in place (ADR 034 addendum).
  - No raw `select(...) <= 0` (TWDT-01).
  - A bin that reads `duneos_bin_args` declares `FS_READ`.
  - Commit before running tests that read the index.
  - A change to what a board links runs on that board before main (LEG-37).

## Scope
1. **Kernel and HAL: the AP security request.**
   - **The request.** `duneos_wifi_ap_start` gains a way to ask for:
     - key management: WPA-PSK (WPA1), WPA2-PSK, WPA/WPA2 mixed, WPA3-SAE, or WPA2-PSK/WPA3-SAE transition;
     - the pairwise cipher set: TKIP, CCMP, TKIP+CCMP, GCMP or GCMP-256;
     - PMF: capable or required.
     The form is the Builder's, either flag bits or a new export (Q1).
   - **Existing callers are unchanged.** No new bits, `psk`, gives what the radio does today (WPA2-PSK, TKIP+CCMP); `OPEN` gives open.
   - **Refusals.**
     - A mode the radio or build cannot do returns `-ENOTSUP`: SAE without `CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT`, GCMP without `SOC_WIFI_GCMP_SUPPORT`, any AP on the hosted backend.
     - An impossible combination returns `-EINVAL`: TKIP with SAE, or SAE without PMF required.
   - **Status.** `duneos_wifi_ap_status_t` reports the key management and the cipher in its reserved bytes, so the size stays the same.
   - **ABI.** `DUNEOS_ABI_VERSION` goes from 18 to 19 (17 to 18 is LINUX-01), an additive change with its comment in `abi.h`.
   - **Where the mapping lives.** The mapping from request to ESP-IDF fields stays in `arch/xtensa_esp32s3/hal/hal_wifi.c`, behind a `hal_wifi.h` type that names no ESP-IDF type.
2. **`apps/system/hostapd`, the AP link daemon for `ap0`.**
   - **Invocation.** `hostapd [<config file>]`. The default is `/data/hostapd/hostapd.conf`, else `/etc/hostapd/hostapd.conf`; the whole file wins.
   - **Accepted keys** (`key=value`). `#` comments and blank lines are skipped, and a trailing CR is stripped.
     - `interface=ap0`: only `ap0`; any other value is refused, and the message says the AP interface is `ap0`.
     - `ssid=`: 1-32 bytes, required.
     - `channel=`: 1-13. `0` (ACS) is refused.
     - `hw_mode=g`: other values are refused.
     - `wpa=`: absent, `0`, `1`, `2` or `3`.
     - `wpa_passphrase=`: 8-63 bytes.
     - `wpa_key_mgmt=`: `WPA-PSK`, `SAE`, or `WPA-PSK SAE`. Any other value, such as `WPA-PSK-SHA256`, `SAE-EXT-KEY`, `FT-PSK` or `WPA-EAP`, is refused by name.
     - `wpa_pairwise=` and `rsn_pairwise=`: `TKIP`, `CCMP`, `TKIP CCMP`, `GCMP` or `GCMP-256`. `CCMP-256` is refused.
     - `ieee80211w=`: `1` or `2`. `0` is refused, because the radio is always PMF-capable.
   - **hostapd semantics.**
     - `wpa` absent or `0` gives an open AP. A `wpa_passphrase` present in that case is ignored, as in hostapd, and the reference documents this.
     - `wpa=1` gives WPA-PSK with `wpa_pairwise`.
     - `wpa=2` gives RSN with `rsn_pairwise`.
     - `wpa=3` gives mixed mode. The radio has a single cipher set, so `wpa_pairwise` and `rsn_pairwise` must resolve to the same set; otherwise the file is refused naming `rsn_pairwise`.
     - Defaults follow hostapd: `wpa_key_mgmt=WPA-PSK`, `wpa_pairwise=TKIP`, `rsn_pairwise` = the `wpa_pairwise` value (Q2).
     - SAE is RSN only, so it is refused with `wpa=1` or with TKIP. SAE-only implies `ieee80211w=2`, and `ieee80211w=1` with SAE-only is refused naming `ieee80211w`.
     - A key the radio of this board cannot do is refused at start with `error=ENOTSUP` naming the key, for example GCMP on esp32, or any AP on the Guition.
   - **Refusal messages.** Any key outside the list prints `hostapd: unsupported key '<key>' (line <n>)`. Examples: `driver`, `ctrl_interface`, `wpa_psk`, `sae_password` (Q3), `wep_key0`, `ignore_broadcast_ssid`. A bad value prints `hostapd: invalid value for '<key>' (line <n>)`. Either way the whole file is refused.
   - **Behaviour.**
     - It starts the AP from the file. With no file, or a refused file, it stays running with the AP down and the error published.
     - Verbs `ENABLE`, `DISABLE`, `RELOAD` and `STATUS` follow hostapd's control interface.
       - `RELOAD` makes no API call when nothing changed, and restarts the link when a key changed.
       - A refused file on `RELOAD` leaves a running AP as it was and reports the error (Q6).
     - `-ENOMEM` and `-EIO` are retried at 5, 10, 20, 40 and then 60 s. `-EBUSY`, `-ENOTSUP`, `-EINVAL` and config errors wait for a verb.
     - A stop request stops the AP. A killed hostapd is reaped by the kernel (owner pid).
   - **Addressing.**
     - When `ap0` has no static address set by ifupdown, the start uses the built-in 192.168.4.1/24 and pool .2-.9. This is a named deviation: Linux hostapd addresses nothing.
     - When ifupdown has set `ap0` static, the link comes up alone (`LINK_ONLY`) and the address is ifupdown's.
     - Both orders, hostapd before ifup and ifup before hostapd, end on ifupdown's address with no built-in pool within 2 s.
   - **State file.** `/tmp/state/hostapd`: `state=ENABLED|DISABLED`, `error=<errno name|none>` (a DuneOS key), `ssid=`, `channel=`, `wpa=`, `key_mgmt=`, `pairwise=`, `num_sta=`, `address=`, `owner=<pid>`.
   - **Secrecy.** The passphrase never appears in the state file, a log, stdout or stderr, and its buffer is wiped after the start.
   - **Manifest:** `NET | FS_READ | FS_WRITE`, `requires: {wifi: true}`.
3. **ifupdown: `/etc/network/interfaces`, `ifup`, `ifdown`, `networking`.**
   - **File.** `/data/network/interfaces`, else `/etc/network/interfaces`; the whole file wins.
   - **Accepted stanzas and options:**
     - `auto <if>…` and `allow-hotplug <if>…`;
     - `iface <if> inet static|dhcp|manual`;
     - `iface lo inet loopback`, accepted and a no-op, because `lo` is lwIP's own;
     - options `address <a.b.c.d>[/<prefix>]`, `netmask <a.b.c.d>`, `gateway <a.b.c.d>`, `metric <n>`;
     - `#` comments;
     - `source <path>` with a literal path, one level deep. A glob or a nested `source` is refused (Q8).
   - **Refusals.** Anything else is refused with `ifup: unsupported option '<word>' (line <n>)`, and the stanza is skipped while the others apply. This covers `inet6`, `pre-up`/`up`/`post-up`/`down`/`post-down` hooks, `dns-nameservers`, `hwaddress`, `wpa-*`, `mapping`, and `inet ppp`/`bootp`/`tunnel`.
   - **Meaning.**
     - `static` sets the address and netmask (a `/prefix` wins over `netmask`; a conflict is an error). It also sets `gateway` as the administrator default route (`SIOCADDRT`, ADR 079 addendum) and `metric` (`SIOCSIFMETRIC`).
     - `dhcp` sets the kernel DHCP client method, plus `metric`, plus a `gateway` if one is given.
     - `manual` brings the interface up and sets nothing else.
     - The default route is the kernel's rule: the usable interface with the lowest metric.
   - **`wlan0`.**
     - wifi_daemon keeps the association.
     - `inet dhcp` is the kernel's DHCP client, run on the carrier wifi_daemon brings.
     - `inet static` gives a static address on that carrier, and wifi_daemon is unaffected.
     - `ifdown wlan0` clears `IFF_UP`, so wifi_daemon publishes down and stops reconnecting (ADR 079 addendum).
     - `ifup wlan0` sets it up again. Reconnecting is `iw reconnect`, a named deviation: Debian's `wpa-conf` is refused (Q9).
   - **`ap0`.** `inet static` addresses it for hostapd and dnsmasq.
   - **`eth0`.** Same rules. The stanza is accepted now and waits for the interface (NET-CORE-02).
   - **`ifup` and `ifdown`** (BusyBox): `ifup|ifdown [-a] [-n] [-v] [-f] [-i <file>] [<if>…]`.
     - `-a` acts on every `auto` interface.
     - `-n` prints the actions and makes no ioctl.
     - `-v` prints each action.
     - `-f` acts even if `/tmp/state/ifstate` says the interface is already in that state.
     - `-i` reads another file.
     - An unsupported flag is refused.
     - An interface that is not registered prints `ifup: interface <if> not found` and gives exit 1 for that interface; the others are still processed.
     - `/tmp/state/ifstate` uses Debian's `<if>=<if>` lines.
     - Manifest: `NET | NET_ADMIN | FS_READ | FS_WRITE`, `requires: {net: true}`.
   - **`networking` service.**
     - It does `ifup -a` once.
     - Then, for each `allow-hotplug` interface, and each `auto` interface that was not registered yet, it applies the stanza when the interface first appears (`getifaddrs` polled at most every 2 s).
     - It exits once every listed interface has been applied. The registry keeps the configuration across detach and link loss for the boot.
     - With no file it exits at once.
     - Verb `RELOAD` reapplies changed stanzas.
     - Network boards start it from `init.yaml` (owner Q10 (b)) with `path: /bin/networking.dap`, `restart: no`.
4. **`apps/system/dnsmasq`, the DHCP server on an ifupdown-addressed interface.**
   - **Invocation.** `dnsmasq [-C <file>] [--test]`. The default is `/data/dnsmasq/dnsmasq.conf`, else `/etc/dnsmasq.conf`; the whole file wins. `--test` prints `dnsmasq: syntax check OK.` and exits 0, or prints the error and exits 1.
   - **Accepted:**
     - `interface=<name>`: one per file, required, not `lo` (Q11);
     - `listen-address=<a.b.c.d>`: optional; it must be an address of that interface, otherwise `error=` names `listen-address`;
     - `dhcp-range=<start>,<end>[,<netmask>]`: it must lie in the interface's subnet. A lease-time field is refused, because the kernel server has no lease time;
     - `dhcp-option=3[,<addr>]` and `dhcp-option=option:router[,<addr>]`: with no value, no router is offered. By default the router is offered, as dnsmasq does;
     - `port=0`; `port` absent means no DNS, a named deviation (Q5);
     - `#` comments.
   - **Refusals.** Anything else is refused with `dnsmasq: unsupported option '<key>' (line <n>)` or the `invalid value` form. This includes `dhcp-option=6`, `port=53`, `no-resolv`, `bind-interfaces` and `conf-dir`.
   - **Behaviour.**
     - It never sets an address.
     - It waits until the interface has a static address set by ifupdown, then starts the kernel DHCP server with the range and router flag.
     - On a built-in-addressed or DHCP-client interface it publishes `state=error error=EADDRNOTAVAIL` with a message saying the interface needs an `inet static` stanza.
     - It re-checks when the interface's address changes, and on `RELOAD`.
   - **Verbs and state.** Verbs `RELOAD` and `STATUS`. `/tmp/state/dnsmasq`: `interface=`, `address=`, `range=`, `router=`, `state=applied|waiting|error`, `error=`.
   - **Manifest:** `NET | NET_ADMIN | FS_READ | FS_WRITE`, `requires: {net: true}`.
5. **`apps/system/bin/hostapd_cli`.**
   - Usage: `hostapd_cli [-i ap0] status|all_sta|enable|disable|reload`.
   - `status` prints the state file's `key=value` lines.
   - `all_sta` prints one MAC per station, plus an `ip=` line when a lease is known.
   - `enable`, `disable` and `reload` send the verb, then wait up to 10 s for the state. Exit 0 on success. On failure they print `error=` and exit 1.
   - With no daemon: `hostapd_cli: hostapd not running`, exit 1.
   - It never takes or prints a passphrase.
6. **Settings.**
   - The Network panel gets an "Access point" row from `/tmp/state/hostapd`: off, on (ssid, address, stations, security), or the error.
   - Actions: SSID, passphrase (masked, 8-63 bytes checked before any write), and on/off.
   - **Saving** rewrites `/data/hostapd/hostapd.conf`, creating `/data/hostapd/` if needed.
     - It sets `ssid=`, `wpa=2`, `wpa_key_mgmt=WPA-PSK`, `rsn_pairwise=CCMP` and `wpa_passphrase=`.
     - If the file is absent it also writes `interface=ap0`, `hw_mode=g` and `channel=1`.
     - Every other line is kept verbatim.
     - If hostapd runs, it then sends `RELOAD`.
   - **On/off.** "On" starts `hostapd` by name, or sends `ENABLE` if it already runs. "Off" sends `DISABLE`. Without the app the row reads `hostapd not installed`. The state does not persist across a reboot (Q7).
   - The passphrase is never displayed.
   - The logic is in `settings_model.c`. No `NET` bit is added. Any `heap_size` raise is measured.
7. **SDK.**
   - **`httpd_listen_on(s, listen, port)`.** `listen` is NULL or `*`, a dotted IPv4 address, or an interface name resolved through `getifaddrs`.
     - With an interface name it retries in `httpd_poll` until an address appears, and re-resolves after a loss.
     - A port in use gives `-EADDRINUSE`.
     - `httpd_listen` is unchanged.
   - **New `sdk/net/httpc.c` and `include/duneos/httpc.h`.** An HTTP/1.0 GET client for `http://host[:port]/path`, with the host given as a literal or through `getaddrinfo`.
     - It returns the status and hands the body to a callback, with a total timeout.
     - No TLS and no redirects.
     - The pure part is kept apart from the socket glue.
8. **`apps/system/bin/wget`** (BusyBox subset).
   - Usage: `wget [-q] [-O <file>|-O -] [-T <sec>] <url>`. Without `-O` it writes to the last path component, or `index.html`.
   - Exit 0 on 2xx and 1 on any failure. stderr gives `server returned error: <code>` or the errno text.
   - Manifest: `NET | FS_READ | FS_WRITE`, `requires: {net: true}`.
9. **`apps/user/web_hello`.**
   - `GET /` returns a body containing `DuneOS web OK`, through the SDK httpd.
   - `-p [<addr>|<ifname>:]<port>`, after BusyBox httpd; the default is any address, port 80.
   - No `duneos_wifi_*` call.
   - Manifest: `NET | FS_READ`, `requires: {net: true}`.
10. **`ap_smoke` stays** as the app that owns the AP itself. It is rebuilt unchanged against ABI 19, and its doc notes the `-EBUSY` it gets from hostapd and that hostapd gets from it.
11. **Profiles.**
    - The new apps and bins go where the full-profile tests require them.
    - No shipped `init.yaml` starts `hostapd` or `dnsmasq`; network boards start `networking` (Q10 (b)).
    - No image ships `hostapd.conf`, `dnsmasq.conf` or `network/interfaces`.
12. **Docs.**
    - `docs/dev`:
      - "Networking": the services, the boot flow, and config examples for STA only, AP only (hostapd alone), AP with ifupdown and dnsmasq, STA+AP, and an `eth0` stanza;
      - "Serving the network from an app", replacing the "Access point" section of `writing-an-app.md`;
      - references for `hostapd.conf`, `interfaces` and `dnsmasq.conf`, each with every accepted key and every named deviation;
      - `hostapd_cli`, `ifup`/`ifdown`, `wget`;
      - the AP API security request and ABI 19.
    - `docs/user`: Settings AP; writing the files on the device with `edit` or `echo >`; who can read the passphrase.
    - ADR 079 gets a "services" addendum covering the AP security request, the three services and how they interact.
    - CHANGELOG, the ROADMAP row and §6 rows. WIFI-AP-01's §6 rows point to AC31/AC35. A follow-up row reads "per-path / group permission model for /data secrets", and the ADR 083 rename debt is unchanged.
13. **Builder rules.**
    - Never `git commit --amend`, `git reset`, `git restore`, `git checkout -- <path>`, `git stash` or `git worktree remove`.
    - Never commit or restore `dependencies.lock`.
    - Every factory cycle runs with `--no-ship`.
    - Commit before running tests that read the index.
    - `docs/` is product docs.
    - No WiFi credential in any tracked file, commit, PR, log, klog or argv. Board scripts use open test APs only.
    - Never read or print `/data/wifi/known.yaml`, `/etc/wifi/known.yaml`, or a board's `hostapd.conf` other than a script's own open test file.
    - No sound on boards.
    - No worktrees or builds in `/tmp`.

## Acceptance criteria

### Build
- [ ] AC1 — **Builds.**
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for m5stack-cardputer, lilygo-t-embed-cc1101, guition-jc4880p443c and kincony-A16.
  - `python3 tools/dbt.py buildall` passes.
  - Every new app and bin builds, or is skipped by its `requires`.
  - `symcheck` passes.
  - `test_bin_args_need_fs_read.py` and the full-profile tests pass.

### Kernel AP security (`tests/host/test_ap_auth.c`, pure request-to-HAL mapping with ESP-IDF-free stubs)
- [ ] AC2 — **Mapping.**
  - Each request maps to the expected HAL key management, cipher and PMF: WPA-PSK/TKIP, WPA2/CCMP, mixed TKIP+CCMP, SAE/CCMP with PMF required, transition WPA-PSK+SAE with PMF capable, and WPA2/GCMP-256.
  - TKIP with SAE, and SAE without PMF required, give `-EINVAL`.
  - GCMP without GCMP support, SAE without SAE support, and any AP on the hosted backend give `-ENOTSUP`.
- [ ] AC3 — **Compatibility and ABI.**
  - A call with no new bits and a passphrase gives the same HAL request as before (WPA2-PSK, default cipher set). `OPEN` gives open.
  - `DUNEOS_ABI_VERSION` is 17, with an additive comment.
  - `sizeof(duneos_wifi_ap_status_t)` is unchanged (host layout assert), and its new fields are filled.
  - `hal_wifi.h` names no ESP-IDF type (pytest on the index).

### hostapd (`tests/host/test_hostapd.c`: fake AP API, fake files, fake clock, fake registry)
- [ ] AC4 — **Parse.**
  - A file with every accepted key parses to the expected record, and the same file with CRLF endings gives the same record.
  - Each of these gives the exact message of Scope 2 and no start: `driver=nl80211`, `ctrl_interface=…`, `wpa_psk=…`, `sae_password=…`, `channel=0`, `hw_mode=a`, `interface=wlan0`, `wpa_key_mgmt=WPA-EAP`, `rsn_pairwise=CCMP-256`, `ieee80211w=0`, a 7-byte passphrase, a missing `ssid`.
- [ ] AC5 — **Security semantics.**
  - `wpa=1` with no cipher keys gives WPA-PSK/TKIP. `wpa=2` with `rsn_pairwise=CCMP` gives WPA2/CCMP.
  - `wpa=3` with `wpa_pairwise=TKIP CCMP` and no `rsn_pairwise` gives mixed TKIP+CCMP. `wpa=3` with `wpa_pairwise=TKIP` and `rsn_pairwise=CCMP` is refused naming `rsn_pairwise`.
  - `wpa_key_mgmt=SAE` gives SAE with PMF required, and `ieee80211w=1` with it is refused. `WPA-PSK SAE` gives the transition mode. SAE with `wpa=1` is refused.
  - `wpa` absent with a `wpa_passphrase` gives `DUNEOS_WIFI_AP_OPEN` and a NULL passphrase.
  - A fake `-ENOTSUP` from the API gives `error=ENOTSUP`.
- [ ] AC6 — **Precedence.** `/data` wins over `/etc`, and a path argument wins over both. With no file there is no start, and the state reads `state=DISABLED error=ENOENT`.
- [ ] AC7 — **Verbs.**
  - `ENABLE` starts and `DISABLE` stops. A second `ENABLE` while up makes no call.
  - `RELOAD` with an unchanged file makes no call; with a changed `ssid` it stops then starts.
  - A refused file on `RELOAD` keeps the AP up and sets `error=`.
  - `STATUS` makes no API call.
- [ ] AC8 — **Errors.** `-ENOMEM` is retried at 5, 10, 20, 40, 60 and 60 s. `-EBUSY` gives `error=EBUSY owner=<pid>`, with no retry until `ENABLE`.
- [ ] AC9 — **Addressing.**
  - With no static method on `ap0`, the start uses built-in addressing.
  - With `ap0` static set before the start, the start is `LINK_ONLY`.
  - With `ap0` set static after a built-in start, within 2 s (fake clock) the AP has been restarted `LINK_ONLY` and the built-in pool is gone.
- [ ] AC10 — **Secrets.** A full scenario runs with `wpa_passphrase=SENTINEL-PSK-not-a-secret`: start, `STATUS`, `RELOAD`, `DISABLE`, and the `hostapd_cli status` formatter. The sentinel is absent from every log line, the state file, stdout and stderr, and the buffer is zero after the start.

### ifupdown (`tests/host/test_ifupdown.c`, `test_networking.c`: fake ioctl layer and fake registry)
- [ ] AC11 — **Parse.** This file parses to the expected stanzas:
  - `auto lo` / `iface lo inet loopback`;
  - `allow-hotplug wlan0` / `iface wlan0 inet dhcp` / `metric 600`;
  - `allow-hotplug ap0` / `iface ap0 inet static` / `address 192.168.5.1/24`;
  - `iface eth0 inet static` with address, netmask, gateway and metric 100;
  - a `source` of a second file.

  Each of these is refused with the Scope 3 message naming the word, and the other stanzas still parse: `up …`, `inet6`, `wpa-ssid`, `dns-nameservers`, `/24` together with a different `netmask`, a `source` glob.
- [ ] AC12 — **Apply.**
  - `ifup ap0` issues `SIOCSIFADDR` and `SIOCSIFNETMASK` and sets the method to static.
  - `ifup eth0` also issues `SIOCADDRT` with the gateway and `SIOCSIFMETRIC`.
  - `ifup wlan0` sets the method to DHCP and the metric.
  - `ifdown wlan0` clears `IFF_UP`.
  - A second `ifup ap0` prints that it is already configured and issues nothing; with `-f` it reapplies.
  - `-n -a` prints the actions and issues nothing.
  - An absent interface prints `ifup: interface eth0 not found`, exits 1 and still applies the others.
  - `/tmp/state/ifstate` holds Debian-format lines.
  - A fake `EPERM` is reported for that interface only.
- [ ] AC13 — **networking.**
  - `auto` interfaces present at start are applied.
  - `ap0` registered 6 s later (fake clock) is applied within 2 s of appearing.
  - The service exits once every listed interface has been applied.
  - With no file it exits with no ioctl.
  - `RELOAD` reapplies only a changed stanza.
- [ ] AC14 — **Precedence.** `/data/network/interfaces` wins over `/etc/network/interfaces`, and `-i` wins over both.

### dnsmasq (`tests/host/test_dnsmasq.c`)
- [ ] AC15 — **Parse.**
  - `interface=ap0`, `listen-address=192.168.5.1`, `dhcp-range=192.168.5.2,192.168.5.9,255.255.255.0` and `port=0` parse.
  - Each of these is refused naming the option: `…,12h`, `dhcp-option=6,…`, `port=53`, `no-resolv`, a second `interface=`, `interface=lo`, a missing `interface=`.
  - `dhcp-option=3` with no value gives no router; by default the router is offered.
- [ ] AC16 — **Apply.**
  - With `ap0` static at 192.168.5.1/24, dnsmasq issues only `DUNEOS_SIOCSDHCPSTART`, with the pool and router flag, and never an address ioctl.
  - With `ap0` not yet addressed the state is `waiting`, and the server starts at the first poll after the fake reports the static address.
  - A built-in-addressed `ap0` gives `error=EADDRNOTAVAIL`.
  - A `listen-address` that is not on the interface, or a range outside the subnet, gives an error naming the key.
  - `RELOAD` with an unchanged file issues nothing.
- [ ] AC17 — **`--test`.** A valid file prints `dnsmasq: syntax check OK.` and exits 0; an invalid one exits 1. Neither issues an ioctl.

### CLI, Settings, SDK, apps
- [ ] AC18 — **`hostapd_cli`** (`tests/host/test_hostapd_cli.c`).
  - `status` output for: down; up WPA2 with 2 stations; up owned by another pid.
  - `all_sta` output with and without a lease.
  - A state file with `error=EBUSY` gives exit 1.
  - A failed send gives the "not running" message.
- [ ] AC19 — **Settings model** (`test_settings_model.c`).
  - The AP row reads down, up (security shown), error, or not installed.
  - A 7-byte or 64-byte passphrase is refused before any write.
  - A rewrite keeps a comment line, `channel=6` and an unknown line verbatim, and sets `ssid`, `wpa=2`, `wpa_key_mgmt`, `rsn_pairwise` and `wpa_passphrase`.
  - An absent file gets the full default set.
  - On/off maps to start-by-name, `ENABLE` or `DISABLE`.
- [ ] AC20 — **httpd listen** (`test_httpd.c`).
  - `*` and NULL bind any address; `192.168.4.1` binds that address; `ap0` is resolved through a fake `getifaddrs`.
  - `ap0` with no address is pending, then binds at the first poll after an address appears.
  - `EADDRINUSE` is reported as `-EADDRINUSE`.
- [ ] AC21 — **httpc** (`tests/host/test_httpc.c`).
  - URL parse: port defaults to 80, path to `/`, and `https://` gives `-ENOTSUP`.
  - The request bytes are exact.
  - `Content-Length` and close-delimited bodies both work.
  - Input split across 1..n reads gives the same result.
  - An oversized header block gives `-E2BIG`.
- [ ] AC22 — **wget** (pure unit).
  - Flags parse: `-q`, `-O -`, `-O f`, `-T 5`.
  - The default name is taken from the URL, or `index.html`.
  - 200 exits 0; 404 exits 1 with `server returned error: 404`; a timeout exits 1.
- [ ] AC23 — **Link-agnostic apps.** A pytest on the index asserts that `apps/user/web_hello/` names no `duneos_wifi_`, `wlan0` or `192.168.` literal and makes no `socket`/`bind`/`listen`/`accept` call.
- [ ] AC24 — **Loop hygiene.** A pytest asserts that `hostapd`, `dnsmasq` and `networking` contain no raw `select(...) <= 0`, and that their state files are written in place after the first write.

### Repository, profiles, docs
- [ ] AC25 — **No credential in the tree.** `tools/dbt/tests/test_no_wpa_passphrase_in_repo.py` reads the index. It fails on any `wpa_passphrase=` line, and on any file named `hostapd.conf`, `dnsmasq.conf` or `interfaces`, under `boards/`, `profiles/`, `tests/board/` and `apps/`. The PR records the negative case.
- [ ] AC26 — **Only `networking` auto-starts (Q10 (b)).**
  - No `boards/*/init.yaml` and no profile names `hostapd` or `dnsmasq`; network-board profiles start `networking` with `restart: no`.
  - No staged image contains `/etc/hostapd/hostapd.conf`, `/etc/dnsmasq.conf` or `/etc/network/interfaces`.
  - `dbt system check` passes for every profile.
- [ ] AC27 — **Docs.**
  - The pages of Scope 12 exist and are in the nav.
  - The references list every accepted key and value, every named deviation, and the ADR 083 counterpart table, and say who can read the passphrase.
  - `test_wiki_is_product_docs.py` passes.
- [ ] AC28 — **Records.**
  - CHANGELOG `[Unreleased]` mentions ABI 19.
  - ROADMAP has the row, the §6 rows for AC30-AC35 and the follow-up row.
  - The ADR 079 addendum exists.
  - `dbt port-inventory --check` passes.
  - The CI `FLOOR` is raised.
- [ ] AC29 — **Host suite.** `make -C tests/host test` passes, with the new suites registered and their binaries in `.gitignore`.

### Board runs (orchestrator, headless, checked-in `tests/board/*.yaml`, open test APs only)
- [ ] AC30 — **Boot and STA only.**
  - Each board does 3 cold boots with no alert in `klog`. This is the LEG-37 check of the ABI 19 kernel.
  - The T-Embed (3-4) is on its known network and runs `web_hello`.
  - From the CardPuter (3-2), `wget -q -O - http://<T-Embed wlan0>/` prints `DuneOS web OK` and exits 0.
  - A second `web_hello` on port 80 names `EADDRINUSE`.
- [ ] AC31 — **AP from the shell, CardPuter as AP, hostapd alone.**
  1. On the CardPuter, write an open `/data/hostapd/hostapd.conf` with `mkdir` and `echo … >`/`>>` (`interface=ap0`, `ssid=duneos-ap-test`, `channel=1`, `hw_mode=g`), then `start hostapd` and `start web_hello`. `hostapd_cli status` shows `state=ENABLED`.
  2. On the T-Embed:
     - `iw scan` lists the SSID;
     - `iw join --temp duneos-ap-test` gets an address in .2-.9;
     - `ping -c 3 192.168.4.1` gets 3 replies;
     - `wget -q -O - http://192.168.4.1/` prints `DuneOS web OK`.
  3. Back on the CardPuter:
     - `hostapd_cli all_sta` lists the T-Embed's MAC and IP;
     - after `echo driver=nl80211 >> …`, `hostapd_cli reload` exits 1 naming `driver`, and the AP stays up;
     - `hostapd_cli disable` makes the SSID disappear from the next scan within 10 s, and `enable` brings it back;
     - `stop hostapd` takes the AP down.
  4. The PR records `free` (internal, largest block) at three points: idle; hostapd running; AP up with one station after one page.
- [ ] AC32 — **STA+AP with ifupdown and dnsmasq on the T-Embed.**
  1. The script writes:
     - `/data/network/interfaces`: `allow-hotplug wlan0` / `iface wlan0 inet dhcp` / `metric 600`, and `allow-hotplug ap0` / `iface ap0 inet static` / `address 192.168.5.1/24`;
     - `/data/dnsmasq/dnsmasq.conf`: `interface=ap0`, `listen-address=192.168.5.1`, `dhcp-range=192.168.5.2,192.168.5.9,255.255.255.0`, `port=0`;
     - an open `hostapd.conf`.
  2. `ifup -n -i /data/network/interfaces ap0` prints the plan (`-a` covers `auto` stanzas only, as Linux does, and the file has `allow-hotplug` ones), and `dnsmasq --test` prints `syntax check OK.`
  3. Start `networking`, `hostapd`, `dnsmasq` and `web_hello`. Listening on one interface is what this point tests, not two instances of one program (the shell refuses a second background instance of a name, a Linux deviation left to an owner decision): the board script runs `web_hello` on every interface, then stops it and runs `web_hello -p ap0:8080`, then stops that and runs `web_hello` again, and the CardPuter's fetches step through the three phases.
     - `ifconfig` lists `wlan0` and `ap0` with addresses and the default route via `wlan0`;
     - `networking` has exited (`ps`).
  4. The CardPuter joins the test AP and gets a .5.x address. `wget` of `http://192.168.5.1/` and of `http://192.168.5.1:8080/` both succeed.
  5. The CardPuter goes back to its known network. `wget http://<T-Embed wlan0>/` succeeds, and `…:8080/` exits 1 naming the refused connection. The message goes to `wget`'s stderr, which reaches the console only through LINUX-01's per-child stderr route: this point is to be re-run on a tree that contains LINUX-01, and NET-SVC-01 merges after it.
  6. On the T-Embed, `ifdown wlan0` publishes wifi down with no reconnect for 30 s. `ifup wlan0` followed by `iw reconnect` restores the address.
  7. The run notes whether AP stations dropped during scans.
- [ ] AC33 — **Order independence.** On the CardPuter, start `hostapd` with built-in addressing, then run `ifup ap0` with the AC32 `ap0` stanza. Within 5 s `ifconfig ap0` shows 192.168.5.1, and a T-Embed join gets a .5.x address once dnsmasq runs.
- [ ] AC34 — **Kill loop.** On the CardPuter, with an open `hostapd.conf`, run `start hostapd` and then `kill hostapd` 20 times. Afterwards:
  - no reboot;
  - no `klog` alert;
  - `start hostapd` followed by `hostapd_cli status` shows `ENABLED`;
  - internal `free` is stable from the end of the first start/kill cycle (two further cycles agree within 1 KiB), and the residue of that first cycle is at most the itemised figure of `specs/SPEC-net-svc-01b-board-run-corrections.md` (7488 B on the CardPuter). The first-use residue measured on the board before NET-SVC-01B was 12780 B.
- [ ] AC35 — **Owner session (human, may be pending).** On the CardPuter:
  1. In Settings, type an SSID and a WPA2 passphrase, then turn the AP on. A phone joins, shows WPA2 and loads `web_hello`. Turning it off removes the SSID.
  2. With `edit /data/hostapd/hostapd.conf`, set `wpa_key_mgmt=SAE` and `hostapd_cli reload`. A WPA3 phone joins and shows WPA3.
  3. Set `wpa_key_mgmt=WPA-PSK SAE` with `rsn_pairwise=CCMP`. Both a WPA2-only and a WPA3 client join, if available.
  4. Set `wpa=3` with `wpa_pairwise=TKIP CCMP`. A client joins.
  5. `klog` piped on the PC through `grep -c -F -f <owner's local passphrase file>` prints 0.
  6. The passphrase is never displayed.

## Out of scope
- webd, portals, mDNS, a firewall, forwarding or NAT.
- Ethernet's driver and its runs (NET-CORE-02). Only the `eth0` stanza is accepted now.
- The M5Stack Core run.
- hostapd: 5 GHz, ACS, hidden SSID, WEP, `wpa_psk` hex keys, `sae_password`, enterprise, OWE, FT.
- dnsmasq: DNS, `conf-dir`, lease times, a leases file.
- ifupdown: hooks, IPv6, `mapping`, `wpa-*`, PPP.
- Renaming `wifi_daemon`/`iw` (the ADR 083 debt).
- Setting forms of `ifconfig` and `route`.
- Per-path protection of `/data` (a follow-up row).
- Kernel changes other than Scope 1.
- BALA-02.

## Risks
- **RAM on the CardPuter.** hostapd and dnsmasq are each resident at roughly 8-12 KiB, on top of about 45 KiB for WiFi and lwIP and the AP itself. `networking` and `ifup` are not resident once done. hostapd alone with built-in addressing is the light setup, and an app may still own the AP. AC31 and AC34 measure it.
- **ABI 19 and LEG-37.** The AP change alters what the CardPuter and T-Embed link, so AC30 boots both. If `hal_wifi_hosted.c` changes, the Guition links it too (Q12).
- **hostapd's TKIP default.** A `wpa=2` file with no cipher key gives WPA2/TKIP, which modern phones may refuse or slow down. Settings and the docs' example write `rsn_pairwise=CCMP` (Q2).
- **Mixed mode.** `wpa=3` cannot carry different WPA and RSN ciphers, because the radio has one cipher set.
- **SAE cost.** SAE uses mbedTLS big-number work on the AP. Its heap peak on the CardPuter is unmeasured, and AC35 notes it.
- **The passphrase is readable by every FS_READ app** (ADR 011/046/047). The docs say so; the fix is the follow-up row.
- **`networking` waits forever** on a board whose WiFi never starts, for its `allow-hotplug wlan0`/`ap0` stanzas (one small resident task). `ps` shows it.
- **Shell quoting** of `=`, `#` and `/` in `echo` arguments is exercised by AC31/AC32.
- **Copied Linux files.** A `hostapd.conf` copied from a howto (`driver=nl80211`, …) is refused until it is trimmed.
- **Channel coupling** in STA+AP: AC32 records it.
- **IPC authority.** Any app can send the verbs (ADR 044 (e)). No verb carries a value.
- **Known networks on the station board.** `iw join --temp` does not save the test AP.

## Open questions (defaults taken)
- Q1 — **Form of the AP security request.** Options: (a) new flag bits in `flags`; (b) a new export taking a config struct.
  Default: (a). It is the smallest additive ABI change (17): existing callers and the export table stay as they are, and 32 bits hold key management, cipher and PMF.
- Q2 — **Cipher default when no `*_pairwise` key is given.** Options: (a) hostapd's (`wpa_pairwise=TKIP`, `rsn_pairwise` = `wpa_pairwise`); (b) CCMP.
  Default: (a), per the owner's "follow hostapd". Settings and the docs always write CCMP.
- Q3 — **`sae_password`.** Options: (a) refused; (b) accepted when it equals `wpa_passphrase` or `wpa_passphrase` is absent.
  Default: (a). The radio holds one password, and a second file key multiplies the places a secret sits.
- Q5 — **dnsmasq with `port` absent.** Options: (a) accept, no DNS, documented; (b) require `port=0`.
  Default: (a).
- Q6 — **`RELOAD` with a refused file.** Options: (a) keep the running AP; (b) stop it.
  Default: (a). A typo made on the device must not cut the link the user is on.
- Q7 — **Settings scope.** Options: (a) WPA2-CCMP only, on/off for this boot; (b) a security choice (WPA2/WPA3/transition) and persistence.
  Default: (a). Other modes are an `edit` away, and persistence would mean editing `init.yaml`.
- Q8 — **ifupdown `source`.** Options: (a) literal path, one level; (b) Debian's `source /etc/network/interfaces.d/*` glob.
  Default: (a). It is cheap; (b) waits for a user.
- Q9 — **`ifup wlan0` and association.** Options: (a) ifup sets flags and method only; reconnecting is `iw reconnect`; (b) ifup also sends `RECONNECT` to wifi_daemon.
  Default: (a). Debian ties this to `wpa-conf`, which belongs to the `wpa_supplicant` rename debt (ADR 083).
- Q10 — **Starting `networking` at boot.** Options: (a) not in shipped profiles (owner decision 3); (b) in profiles of boards with a network, `restart: no`. It exits at once with no file, so it costs no resident RAM, and without it an `interfaces` file written on the device does nothing after a reboot (ADR 083 §3).
  Default: (a), as decided. (b) is recommended for the owner to confirm.
- Q11 — **Several interfaces in one `dnsmasq.conf`.** Options: (a) one `interface=`; (b) several, with ranges matched by subnet.
  Default: (a), until Ethernet gives a second DHCP-served interface.
- Q12 — **Guition check.** Options: (a) if `hal_wifi_hosted.c` changes, one cold boot on the Guition (3-1) by the orchestrator; (b) keep the hosted signature untouched so the Guition links nothing new.
  Default: (b) where the request type allows it, else (a).
- Q13 — **A WPA2/WPA3 board script with a public throwaway passphrase.** Options: (a) no, open APs only, with WPA modes in the owner session; (b) allow one in `tests/board/`.
  Default: (a). It keeps AC25 absolute.

## NET-CORE-02 against ADR 083 and `/etc/network/interfaces`
What NET-CORE-02 (`specs/SPEC-net-core-02-ethernet-on-netdev.md`) needs to change:
- **Policy moves to the interfaces file.** Its defaults (`dhcp`, metric 100) stay as kernel defaults. Policy is an `iface eth0 inet dhcp|static` stanza with `metric`/`gateway`, applied by `ifup`/`networking`. `eth0` must be registered non-transient, and must keep its configuration across carrier loss and cable replug, so an `allow-hotplug eth0` stanza applies once and holds.
- **Its AC7 board run** writes `/data/network/interfaces` (`eth0` metric 100, `wlan0` metric 600) and checks the fail-over on that file, not on built-in defaults. It should also take back the old "eth0 uplink + hostapd AP" scenario.
- **Its Q1 ("keep `/dev/eth0`")** must carry an ADR 083 §4 reason or a deprecation. Linux has no `/dev/eth0`: the MAC is `SIOCGIFHWADDR` and the link is `IFF_RUNNING` (or `SIOCETHTOOL` `ETHTOOL_GLINK`). `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` and the `duneos_eth_get_info` export are DuneOS inventions. Suggested: keep them for compatibility with that written reason, document the Linux faces as the supported ones, and plan their removal.
- **Its AC5** builds "a test board config with Ethernet and no WiFi", but `boards/**` is out of its scope. Either add a test board, or regenerate one into a temporary tree.
- **Its Scope 2 and Scope 3 change what the CardPuter and T-Embed link** (the shared lwIP start, and the socket exports gated by a network condition). LEG-37 therefore requires boot runs on those two boards, which the spec does not list.
- **Depends on:** add "NET-SVC-01 (the ifupdown file and bins)" for the AC7 form.

What can be built and host-tested without the kincony-A16:
- AC1, the build for all four boards, kincony-A16 included as a build target.
- AC2, the no-`esp_netif` pytest.
- AC3, `test_eth_netif.c` with a fake `hal_eth`, plus an `ifup eth0` case reusing this spec's fake layer.
- AC4, one stack start in both orders.
- AC5, the exports pytest. The Ethernet-only build needs the board-config fix above.
- AC6, the records.

Only AC7 needs the board. Suggested split:
- **NET-CORE-02a:** one lwIP start, the any-link export condition, and `eth0` registration semantics. It is board-run on the CardPuter and T-Embed and can merge now.
- **NET-CORE-02b:** `hal_eth` moved onto netdev, with the kincony run. It waits for the bench (LEG-37).

Paths read on origin/main:
- /home/naej/repos/DuneOS/docs/adr/079-network-interfaces-netdev-layer.md
- /home/naej/repos/DuneOS/docs/adr/044-daemon-control-plane.md
- /home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/wifi.h
- /home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/hal_wifi.h
- /home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/abi.h
- /home/naej/repos/DuneOS/kernel/duneos_kernel/include/duneos/net.h
- /home/naej/repos/DuneOS/kernel/duneos_kernel/src/drivers/net/netdev.c
- /home/naej/repos/DuneOS/kernel/duneos_kernel/src/init.c
- /home/naej/repos/DuneOS/arch/xtensa_esp32s3/hal/hal_wifi.c
- /home/naej/repos/DuneOS/arch/xtensa_esp32s3/hal/hal_wifi_hosted.c
- /home/naej/repos/DuneOS/specs/SPEC-net-core-02-ethernet-on-netdev.md

ADR 083 was read from `origin/factory/adr-083-linux-userland`. The SAE and GCMP support claims come from the local ESP-IDF v6.0.1 tree under `/home/naej/.espressif/v6.0.1/esp-idf`: `components/esp_wifi/Kconfig:324` and `components/soc/esp32s3/include/soc/soc_caps.h:513`.

## Orchestrator note (2026-12-22)
- ABI number: PWR-03 and BALA-03 already take 17 on their branches; this spec takes the next free number at merge time, not a fixed 17.

- Owner decision Q10: (b). Profiles of boards with a network start `networking` from `init.yaml` with `restart: no` (it exits at once with no interfaces file); hostapd and dnsmasq still do not auto-start. AC26 is adjusted accordingly.
- Board runs (AC30-AC34) are the orchestrator's; builders do not open serial ports.

## Board runs round 1 (orchestrator, 2026-12-23)
Kernel and sysbin flashed from `bddb2dd8` on the CardPuter (3-2) and the T-Embed (3-4). The Guition was not plugged in, so its cold boot (Q12, `hal_wifi_hosted.c` changed) is still open.

**Profiles.** No checked-in profile has hostapd, dnsmasq, hostapd_cli, ifup/ifdown, wget and web_hello in flash: the `-full` profiles put them on the SD, and the SD copies were not used. Each board got a local, uncommitted profile instead:
- CardPuter: `cardputer-default` plus those seven bins, with `wifi_daemon` not auto-started (the scripts start it). sysbin 548.0 KB, 137/256 blocks, margin 26 blocks.
- T-Embed: `t-embed-default` plus wifi_daemon, networking (`restart: no`), ifconfig, iw, ping and the seven bins. sysbin 544.0 KB, 136/256 blocks, margin 26 blocks.
- No app came from `/sd` in any step.

The boots in these runs are `reboot`s from the shell, not power cycles: neither board can be power-cycled headless.

| Script | Board | Pass |
| --- | --- | --- |
| `smoke.yaml` (LEG-37) | CardPuter | 3/3, 8/8 steps, clean klog before and after each reboot |
| `smoke.yaml` (LEG-37) | T-Embed | 3/3, same |
| AC30 `net_svc_ac30_server` | T-Embed | 3/3 (9/9), one boot each; the second `web_hello` prints `EADDRINUSE` |
| AC30 `net_svc_ac30_client` | CardPuter | 3/3 (6/6), `DuneOS web OK` from the T-Embed's wlan0 |
| AC31 `net_svc_ac31_ap` | CardPuter | 3/3 (14/14) |
| AC31 `net_svc_ac31_peer` | T-Embed | 2/3 with the fixed script (run 1 used the old `ping -c`) |
| AC31 `net_svc_ac31_after` | CardPuter | 2/2 with the fixed script (19/19); run 1 13/14 with the old script |
| AC32 `net_svc_ac32_tembed` | T-Embed | 0/3 (43-44/45) |
| AC32 `net_svc_ac32_peer` | CardPuter | 0/3 (run 3, fixed script: 11/13) |
| AC33 `net_svc_ac33_order` | CardPuter | 2/2 (19/19) |
| AC34 `net_svc_ac34_killloop` | CardPuter | 1/1 (96/96), but the `free` criterion fails, see below |

No run had a canary, watchpoint, task-watchdog, panic or `previous reset:` line in `klog`, and no board rebooted on its own.

**AC31 `free` on the CardPuter** (internal free / largest block; the three runs agree within 40 B):
- idle: 174772 / 116736;
- hostapd and web_hello running: 126368 / 67584;
- AP up with one station after one page: 124960 / 67584.

**AC31 scans from the T-Embed** (runs 2 and 3): the SSID is absent from a scan run during `disable`, back after `enable`, and absent after `stop hostapd`. `all_sta` lists the station's MAC and `ip=192.168.4.2`. The station got .2 each time.

**AC34 `free` on the CardPuter**: 174772 / 116736 before the loop, 161992 / 73728 after it. That is 12780 B lower, so the 1 KiB criterion fails.
- The loss is all in the `services` row of `free` (10668 → 23448), while `ps` shows only usb_shell and kb_iomatrix.
- Five more start/kill cycles afterwards left free at exactly 161992 / 73728, so nothing is lost per cycle.
- It is a one-time residue of the first WiFi start that `driver deinit` does not return. Each `driver init` starts again from 164684.
- Product side. Either the residue is freed, or the criterion is restated as "after the first cycle".

**Failures and causes**
- Script, fixed in `4e5b86ef`:
  - `net_svc_ac31_peer`: DuneOS `ping` takes `ping <host> [count]`. `-c` was resolved as a host name, and ping exited 0 anyway.
  - `net_svc_ac31_after`: `hostapd_cli status` exits 1 while the refused reload's error is published, which `hostapd-cli.md` documents. Also, `enable` after the refused reload re-read the file that still held `driver=`, so the re-enable was never tested. The script now rewrites the file first.
  - `net_svc_ac32_peer`: `iw reconnect` only turns auto-connect back on, and the CardPuter stayed on the test AP (`ifconfig` showed 192.168.5.2 afterwards). The script now runs `iw disconnect` first. With that change, run 3 got `DuneOS web OK` from the T-Embed's wlan0.
- Product, AC32 point 3: `run -b web_hello -p ap0:8080` prints `run: web_hello already running` and exits 1 in all three runs. The shell refuses a second background instance with the same manifest name (`shell_cmds.c` `run_background`, outside this spec's files). AC32 therefore cannot start two web_hello from the shell, so the `:8080` fetch over ap0 fails every time. This needs a decision: lift the rule for `run -b`, or use a second binary or a different AC.
- Product, AC32 point 5:
  - `wget` writes its errors to `STDERR_FILENO`, and nothing reaches the shell console: neither `connection refused` nor its own usage line (`wget` with no argument exits 2 and prints nothing). The exit code is right, but "naming the refused connection" fails.
  - Every other bin, ifup included, writes to stdout.
- Spec wording, AC32 point 2: `ifup -n -a` prints nothing, because the file has only `allow-hotplug` stanzas and `-a` covers `auto` only. That is the documented behaviour (`interfaces.md`). `ifup -n -i <file> ap0` prints the plan (`set up`, `stop dhcp server`, `set address`, `set netmask`). The script asserts only the exit code, so nothing failed. AC32 should name an interface or add an `auto` line.
- Unresolved, not attributed to the product under test: four commands gave no exit status within their timeout although their effect happened:
  - `iw join --temp duneos-ap-test` three times (AC31 run 3, AC32 runs 1 and 3). Each time the station associated and got its address, and the next steps used it.
  - `echo dhcp-range=… >> dnsmasq.conf` twice (AC32 runs 1 and 3). `dnsmasq --test` and `/tmp/state/dnsmasq` show the line was written.
  - `echo` is a shell builtin and `iw join --temp` only posts one message. The sentinel or the prompt is lost on the console, which points at the shell or the CDC console rather than iw or dnsmasq.
- AC32, observed: the 30 s after `ifdown wlan0` held no reconnect line. `ifup wlan0` + `iw reconnect` restored 10.30.x within 20 s. `ifconfig` listed wlan0 and ap0 with 192.168.5.1, and `networking` had exited. The default route is not shown by `ifconfig`, so it was not checked. Station drops during scans: the CardPuter's link to the T-Embed AP did not drop, but no scan ran while it was joined, so this is not proven.
- AC33 extra (not in the script): with hostapd started first, then `ifup ap0`, then dnsmasq, a T-Embed `iw join --temp` got 192.168.5.2. Passed.
- Seen in passing, pre-existing on main: `free`'s "consumed by" `snprintf` is longer than its buffer, so `put(b, n)` writes bytes past the text. Every `free` shows junk after `services … (ap`.

## Orchestrator ruling after board runs round 1 (2026-12-23) — changes requested
1. **AC34, 12780 B not returned after the first WiFi use** (internal free 174772 → 161992, largest block 116736 → 73728; then stable over 5 more cycles). RAM is the priority: attribute the residue from the code and the `free` accounting (driver, lwIP, netif, daemon pools, supervisor caches), free what can safely be freed when the last interface goes down, and give the bytes per holder for what must stay. Compare with `ifconfig wlan0 down` on main, which returns about 28 KB. Only then restate the criterion as "stable from the end of the first cycle, residue ≤ the itemised figure".
2. **AC32 point 3, second `web_hello`:** the shell refuses a second background instance of one name. The point tests listening on one interface, not two instances: the board script stops the first `web_hello`, then starts `web_hello -p ap0:8080`. Do not change the shell or the slot naming here; two instances of one program is a Linux deviation recorded for an owner decision.
3. **AC32 point 5, `wget` errors on fd 2 are invisible:** wget is right. The missing part is the per-child stderr route of LINUX-01. NET-SVC-01 therefore merges after LINUX-01; do not move wget's messages to stdout. Mark the point as to be re-run on the merged tree.
4. **AC32 point 2:** the script and the AC name the interface (`ifup -n -i <file> ap0`); `-a` covers `auto` stanzas only, as Linux does.
5. **Four commands lost their exit status** (`iw join --temp` ×3, `echo … >> file` ×2 runs) although they took effect. Say from the logs (`DuneOS.harness-wt/_tmp/br/nsvc-*`, copied to `.harness/rec/nsvc/`) whether console bytes were dropped, and whether MAIN-FIX-02's CDC transmit fix or LINUX-01's relay fix covers it. If neither does, describe it for its own ticket; do not fix it here.
No board in this cycle: board runs are the orchestrator's.
