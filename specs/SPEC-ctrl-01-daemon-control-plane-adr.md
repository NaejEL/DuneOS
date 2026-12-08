Status: DELIVERED
Blocking questions: none
Files scope: docs/adr/044-*.md, docs/adr/README.md, ROADMAP.md, CLAUDE.md, specs/SPEC-ctrl-01-daemon-control-plane-adr.md
Depends on: none
Priority: 2

# SPEC — CTRL-01: Daemon control-plane ADR

## Context

- **ROADMAP.** CTRL-01 is at `ROADMAP.md:1198`, in §6ter "Infrastructure, in dependency order". BLE-01 (`:1229`) and SETTINGS-01 (`:1235`) depend on it.
- **Mailbox.**
  - `DUNEOS_MSG_DATA_MAX 64` is at `supervisor.h:32`, and `DUNEOS_MAILBOX_DEPTH 8` at `:31`. `libdune.h:92` hardcodes the same 64.
  - `duneos_send` (`supervisor.c:1197-1219`) does not block (`xQueueSend(..., 0)`), drops the message when the mailbox is full, and returns `-1` rather than `-errno`. It stamps `msg.sender`, which no receiver checks.
  - `duneos_recv` (`:1221-1235`) returns the message length.
- **wifi_daemon.**
  - Its header comment lists the verbs (`wifi_daemon.c:1-24`). The receive loop NUL-terminates the payload (`:328-333`).
  - It handles `SCAN`, `JOIN <ssid>`, `DISCONNECT`, `RECONNECT` and `STATUS` with string compares (`:282-306`). An unknown verb is logged and dropped (`:304`).
  - It never replies over the mailbox. It publishes instead:
    - `/tmp/state/wifi` (`ambient_wifi_t`, `:95`);
    - `/tmp/state/wifi_scan`, a blob stamped with a seq byte (`:44`, `:136`);
    - `/tmp/net_status`, a text file outside `/tmp/state` (`:43`, `:105`).
  - Credentials live in `/data/wifi/known.yaml`, seeded from `/etc/wifi/known.yaml` (`:41-42`), and a legacy `/etc/wifi_daemon/config.yaml` is merged in (`:84`). `JOIN` carries only the SSID; on a miss the daemon re-reads `known.yaml` (`:254-258`).
- **Clients.**
  - The `wifi` app sends `strlen+1` bytes (`wifi.c:94-97`), builds `JOIN` in a `char[64]` (`:290-294`), and starts the daemon if it is absent (`:110-121`). It rewrites `known.yaml` itself (`:139-157`).
  - `iw` sends the same verbs (`iw.c:55`, `:88`, `:110`, `:219`, `:237-238`) and also rewrites `known.yaml` (`:188-194`).
  - The unmerged Settings app never calls `duneos_send`. It reads `known.yaml` directly and chains to `wifi.dap`.
- **Battery.**
  - `battery_daemon` has no mailbox. It writes `battery_info_t` to `DUNEOS_BATTERY_TMPFS_PATH` (`battery_daemon.c:71`), which `boardgen.py:194` sets to `/tmp/battery`.
  - `battery_pub` writes the same file through `AMBIENT_BATTERY_PATH` (`battery_pub.c:39`, `ambient.h:24`).
  - Its configuration is compile-time board data.
- **ADR 027.** It is still Proposed (`027:3`). It grandfathers `/tmp/battery` (`027:59-62`) and names the `wifi` app as the WiFi state producer (`027:69-70`).
- **Numbering.** ADR 044 is free on main and on every branch.

## Scope

Documentation only:

- write ADR 044 in the ADR 000 format, citing what wifi_daemon, the wifi app, iw, battery_daemon and battery_pub do today, naming where they diverge, and stating the rule new daemons follow;
- index it in the README;
- tick CTRL-01 in the ROADMAP;
- correct the ADR count in CLAUDE.md;
- replace `/var/<app>/state.yaml` with `/data/<app>/` at `ROADMAP.md:483`, per DATA-01.

## Acceptance criteria

1. **AC1.** `docs/adr/` contains exactly one `044-*.md`. It carries `**Status:** Accepted · <YYYY-MM-DD>` and the headings `## Context`, `## Decision`, `## Consequences` and `## Alternatives considered`.
2. **AC2.** `## Decision` states:
   - (a) A command is NUL-terminated ASCII: a verb with optional arguments, sent with `duneos_send` to the daemon's slot name. The whole message, NUL included, fits in `DUNEOS_MSG_DATA_MAX`.
   - (b) The mailbox carries no reply. Results and state are small binary structs under `/tmp/state/<name>` (ADR 027). A request that expects a result uses a freshness marker, such as wifi_scan's seq byte.
   - (c) Credentials and persistent config live in files, and a command names them by reference only. A secret never travels in a mailbox payload.
   - (d) An unknown verb is logged and dropped.
   - (e) Delivery is fire-and-forget: a full mailbox drops the message, and the sender is not authenticated (ADR 011).
3. **AC3.** Every `path:line` reference in ADR 044 resolves on `main` to the construct it describes. The ADR cites at least:
   - `supervisor.h:32`;
   - `duneos_send`;
   - wifi_daemon's `handle_cmd` and its receive loop;
   - the `send_cmd` of the `wifi` app and of `iw`;
   - `battery_daemon.c:71`, `battery_pub.c:39`, `ambient.h:24-27` and `boardgen.py:194`.
4. **AC4.** ADR 044 lists the following divergences as follow-up debt that it does not fix:
   - the battery producers have no command surface;
   - `/tmp/battery` sits outside `/tmp/state` and has two macros;
   - `/tmp/net_status` is a text file outside `/tmp/state`;
   - clients rewrite `known.yaml` with no lock;
   - ADR 027 names the wifi app as the producer;
   - the legacy `/etc/wifi_daemon/config.yaml` is still merged;
   - `duneos_send` returns `-1`;
   - `libdune.h:92` hardcodes 64.
5. **AC5.** `docs/adr/README.md` has a 044 row, Accepted, directly after the 043 row.
6. **AC6.** The ROADMAP CTRL-01 line reads `- [x] **CTRL-01` and links the ADR. `ROADMAP.md` contains no `/var/<app>` any more.
7. **AC7.** CLAUDE.md says **45** ADRs, 000 to 044, everywhere it gives the count. `grep -rn '\*\*44\*\* ADRs\|holds \*\*44\*\*' --include=*.md .` returns nothing.
8. **AC8.** `git diff --name-only main...HEAD` lists only paths inside the Files scope.
9. **AC9.** After commit, `python -m pytest tools/dbt/tests -q` passes.

## Out of scope

- Any code change, including the AC4 divergences.
- ADR 027's status.
- Moving `/tmp/battery` or `/tmp/net_status`.
- The ABI.
- Unmerged branches.
- Designing the BLE and audio verbs.

## Risks

- ADR 044 is Accepted while it rests on ADR 027, which is still Proposed; the ADR says so explicitly.
- Line references drift with every merge.
- ADR 000 limits an ADR to one page, so the divergence list must stay compact.
- Stating rules beyond what wifi shows would invent policy (see Q2 and Q3).

## Open questions

- Q1 — Where is the divergence debt recorded?
  Default: only in ADR 044's Consequences.
  Answer: default. (PO, 2026-12-08)
- Q2 — Who writes a daemon's config file?
  Default: bless "clients write, the daemon re-reads on demand" as wifi does, and require each new daemon to document who writes its file.
  Answer: default. (PO, 2026-12-08)
- Q3 — Should the convention reserve a reply channel, for example a reply verb sent to `msg.sender`?
  Default: no. Results go only through `/tmp/state` plus a freshness marker; a future ADR adds replies when a consumer needs one.
  Answer: default. (PO, 2026-12-08)
- Q4 — Is the `/tmp/state/<daemon>` naming normative for new daemons?
  Default: yes, following ADR 027 (`027:61-62`).
  Answer: default. (PO, 2026-12-08)
- Q5 — Should new daemons keep persistent config in `/data/<daemon>/` with an `/etc/<daemon>/` seed?
  Default: yes. Describe wifi's pattern and point to DATA-01 for the helper; CTRL-01 does not depend on DATA-01.
  Answer: default. (PO, 2026-12-08)
