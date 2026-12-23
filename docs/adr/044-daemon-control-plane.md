# ADR 044 — Daemon control plane: verbs in the mailbox, state in `/tmp/state`, secrets in files

**Status:** Accepted · 2026-12-08

## Context

Battery, BLE and audio daemons are coming (ROADMAP §6ter), and each would
otherwise invent its own way to be driven. `wifi_daemon` is the only daemon that
takes commands today, and its clients converged on one shape:

- **Transport.** `duneos_send` (`supervisor.c:1197-1219`) copies at most
  `DUNEOS_MSG_DATA_MAX` = 64 bytes (`supervisor.h:32`) into the destination
  slot's 8-deep mailbox (`:31`) with `xQueueSend(..., 0)`: it never blocks, drops
  the message when the queue is full, and stamps a `sender` nobody checks.
- **Commands.** `handle_cmd` (`wifi_daemon.c:282-304`) matches `SCAN`,
  `JOIN <ssid>`, `DISCONNECT`, `RECONNECT`, `STATUS` by string compare and logs
  anything else; the receive loop NUL-terminates the payload first (`:327-335`).
  The `wifi` app's `send_cmd` (`wifi.c:94-97`) and `iw`'s (`iw.c:53-60`) both send
  `strlen + 1` bytes; `JOIN` is built in a `char[64]` (`wifi.c:289-294`,
  `iw.c:218-220`).
- **Results.** The daemon never replies. It publishes `ambient_wifi_t` at
  `/tmp/state/wifi` and a scan blob at `/tmp/state/wifi_scan` whose first byte is
  a sequence number (`wifi_daemon.c:131`), plus a text `/tmp/net_status` (`:43`).
- **Secrets.** `JOIN` carries the SSID only. Clients write the PSK to
  `/data/wifi/known.yaml` through the SDK writer in `sdk/net/known_yaml.c`
  (`wifi` calls `known_yaml_store_save()`, `iw` calls `known_yaml_save()` on the
  path it located itself); the daemon re-reads
  the file when a `JOIN` misses (`wifi_daemon.c:254-258`).
- **Battery** has no command surface: `battery_daemon` writes
  `AMBIENT_BATTERY_PATH` (`ambient.h:24-27`); `battery_pub` has since been retired by
  ADR 084, which moves the battery state to `/sys/class/power_supply/battery`. Before DUP-10 the daemon used a second macro,
  `DUNEOS_BATTERY_TMPFS_PATH`, emitted by `boardgen.py`.

## Decision

**A daemon is driven by short text verbs over the supervisor mailbox, publishes
everything it knows under `/tmp/state/<name>`, and keeps secrets and config in
files.**

- **(a) Commands.** A command is NUL-terminated ASCII — a verb, then optional
  arguments — sent with `duneos_send` to the daemon's slot name. The whole
  message, NUL included, fits in `DUNEOS_MSG_DATA_MAX`.
- **(b) No reply on the mailbox.** Results and state are small binary structs at
  `/tmp/state/<name>` ([027](027-ambient-system-state.md)). A request that
  expects a result is paired with a freshness marker the client can watch, such
  as `wifi_scan`'s sequence byte.
- **(c) Secrets by reference.** Credentials and persistent config live in files;
  a command names them, never carries them. A secret never travels in a mailbox
  payload. Persistent config lives in `/data/<name>/`, seeded from
  `/etc/<name>/`; DATA-01 will provide the path helper. Clients may write the
  file and the daemon re-reads it on demand, as wifi does; each new daemon
  documents who writes its file.
- **(d) Unknown verbs** are logged and dropped.
- **(e) Delivery is fire-and-forget.** A full mailbox drops the message, and the
  sender is not authenticated — any loaded app runs with full privilege
  ([011](011-threat-model.md)). A daemon must tolerate a lost verb.

This ADR is Accepted while [027](027-ambient-system-state.md), which it rests on
for `/tmp/state`, is still Proposed.

## Consequences

- A new daemon copies wifi's shape and spends no design on transport. A reply
  channel (for instance to `msg.sender`) waits for a consumer that needs one and
  its own ADR.
- Follow-up debt, recorded here and not fixed by this ADR:
  - the battery producers have no command surface;
  - `/tmp/battery` and its path macros are gone (ADR 084: the battery is
    `/sys/class/power_supply/battery/`);
  - `/tmp/net_status` is a text file outside `/tmp/state`;
  - `wifi` and `iw` rewrite `known.yaml` with no lock;
  - ADR 027 names the `wifi` app as the WiFi state producer (`027:69-70`); it is
    `wifi_daemon`;
  - the legacy `/etc/wifi_daemon/config.yaml` is still merged
    (`wifi_daemon.c:84-85`);
  - `duneos_send` returns `-1` instead of `-errno` (ADR 001);
  - `libdune.h:92` hardcodes 64 instead of `DUNEOS_MSG_DATA_MAX`.

## Alternatives considered

- **Request/reply over the mailbox** — rejected for now: no consumer needs it,
  and `/tmp/state` already serves every reader, including the status bar.
- **Binary command structs** — rejected: 64 bytes is enough for a verb and a
  name, text is debuggable from `iw`, and every existing client already sends it.
- **Credentials in the payload** — rejected: the payload is unauthenticated and
  capped at 64 bytes, and a PSK must already persist in a file to survive reboot.

## Addendum — published files are written once at start (RAM-02)

`wifi_daemon` writes `/tmp/state/wifi`, `/tmp/state/wifi_scan`, `/tmp/state/wifi_survey` and
`/tmp/net_status` once before it touches the radio, while free internal RAM still clears
tmpfs's chunk threshold, so each file owns the chunk its later rewrites reuse (ADR 034
addendum). The initial scan blob is `{seq, 0}`; the survey file holds its seq byte alone,
which `wifiscan` reads as no survey yet (a `{seq, 0}` blob would show as a finished survey
with no AP); `/tmp/net_status` holds a bare newline (no `ip=` line, which readers treat as no address). The scan sequence is seeded from
the file at start, as the survey's already was, so a restarted daemon never re-issues the
stale file's sequence. Every failed open or short write of these files is logged (`DLOGW`).

## Addendum 2026-12-23: `wpa_supplicant`'s control verbs, request and reply files

The WiFi daemon is `wpa_supplicant` and its verbs are wpa_supplicant's: `PING`, `STATUS`, `SCAN`, `SCAN_RESULTS`, `LIST_NETWORKS`, `ADD_NETWORK`, `SET_NETWORK`, `GET_NETWORK`, `SELECT_NETWORK`, `ENABLE_NETWORK`, `DISABLE_NETWORK`, `REMOVE_NETWORK`, `SAVE_CONFIG`, `DISCONNECT`, `RECONNECT`, with wpa_supplicant's reply shapes (`OK`, `FAIL`, an id, the `SCAN_RESULTS` table). `JOIN`, `JOINTEMP` and `SURVEY` are gone; a session-only join is `SELECT_NETWORK` on an unsaved open network.

The decision above (a text verb in the 64-byte mailbox, state in files) holds, with two additions. The mailbox carries a request of up to 59 bytes. A longer one, which a `SET_NETWORK` with a key is, is written to `/run/wpa_req` and the mailbox carries only `CTRL`; the daemon wipes the file once read. The answer is `/run/wpa_reply`, a sequence byte then up to 1000 bytes of text, which a client waits on (`<duneos/wpa_client.h>`). This is request/reply over files that the alternatives above rejected for lack of a consumer: `wpa_cli` and the WiFi apps are the consumers now. `GET_NETWORK ID psk` answers `FAIL`, and no key is ever in a reply, a log or a state file. Named deviations: no `/var/run/wpa_supplicant/<if>` socket (no `AF_UNIX`), and `DUNEOS_SURVEY_PASSIVE`, an extension verb ([ADR 083](083-linux-userland-names-and-formats.md)).
