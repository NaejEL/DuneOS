# ADR 053 — The wall clock is set by a userspace SNTP client

**Status:** Accepted · 2026-12-15

## Context

`CLOCK_REALTIME` starts at the epoch on every boot and nothing sets it: `ui_statusbar` draws no clock and Settings → Time reads `not set`. [ADR 013](013-network-architecture.md) assumed lwIP's SNTP client would be "activated by `wifi_daemon`". An app cannot call ESP-IDF, and the kernel exports no way to set the clock.

## Decision

**SNTP runs in userspace.** `sdk/net/sntp.c` (`<duneos/sntp.h>`) builds an SNTPv4 request, validates the reply (mode 4, stratum 1-15, LI not 3, originate timestamp echoed, plausible date) and decides when a sync is due. Its one I/O routine resolves the server, exchanges one UDP packet bounded by `SO_RCVTIMEO` (3 s) and closes the socket on every path. `wifi_daemon` syncs after each transition to connected, retries at its 30 s housekeeping pass after a failure and resyncs every 3600 s. The server is the single constant `pool.ntp.org`; the offset applied is the server's transmit time plus half the measured monotonic round trip.

Why not lwIP's SNTP in the kernel (`esp_netif_sntp`): the packet and schedule logic is host-testable here and not there, it works on any netif without a kernel ESP-IDF touchpoint, and the sockets it needs are already exported to NET apps.

**One new export, one new permission bit.** `settimeofday` is exported as `SYM_P("settimeofday", …, DUNEOS_PERM_TIME)`, `DUNEOS_PERM_TIME = 1u << 12`. The kernel wrapper (`settime.c`, host-tested) refuses a NULL `tv` or a `tv_usec` outside 0..999999 with `EINVAL`, a pointer the user-pointer check rejects with `EFAULT`, and ignores `tz`, as ESP-IDF does. NET would hand the power to move the clock to every network app, so it has its own bit; only `wifi_daemon` declares it. `duneos_api_t` is untouched: apps resolve the name through the symbol table, as they do for sockets. This is additive, so `DUNEOS_ABI_VERSION` goes 5 to 6 and the version to 0.6.0.

## Consequences

- The status-bar clock and Settings → Time appear a few seconds after a known network is joined. Without WiFi nothing changes.
- Any app holding TIME can move the clock backwards.
- `wifi_daemon` blocks for at most one DNS lookup plus 3 s per sync attempt; commands wait in its mailbox.
- Ethernet boards do not sync (no daemon sets the clock for them).
- The clock is not kept across power-off (no RTC).
- Open: a timezone preference read by `ui_statusbar` and a zone picker in Settings → Time need SETTINGS-02's prefs API, which is not on this base. Until then the bar and the panel stay UTC (SETTINGS-06 follow-up in `ROADMAP.md`).
- A board run is required before this is called done (LEG-37: the export table and what `wifi_daemon` links both changed).

## Alternatives

- **`esp_netif_sntp` in the kernel**, started by a wrapper `wifi_daemon` calls: rejected above.
- **No new bit, gate on NET:** rejected, it widens the power to every network app.
- **Extend `duneos_time_api_t`:** rejected, it changes an ABI struct for what a symbol-table row does.

## Addendum 2026-12-23: `ntpd` replaces the SNTP step of the WiFi daemon

SNTP left `wifi_daemon` (now `wpa_supplicant`) and is the separate `ntpd`, with BusyBox's flags (`-n`, `-q`, `-p SERVER`) and the `server HOST [iburst]` subset of `/etc/ntp.conf` (override `/data/ntpd/ntp.conf`); with no server given it asks `pool.ntp.org` as before. It holds the TIME permission, `wpa_supplicant` no longer does. It syncs whenever any interface has a default route, so an Ethernet board syncs too, which the consequence above ("Ethernet boards do not sync") listed as a limit. That path is covered by host tests only: no bench board has an Ethernet link. Where RAM does not allow a resident daemon (boards with no PSRAM), `wpa_supplicant` runs `ntpd -q` after each link-up and every hour while connected. The SNTP client (`sntp.c`) and its scheduler moved with it; `settimeofday` and the TIME bit are unchanged.
