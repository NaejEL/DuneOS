# ADR 038 — Userspace logging: `dlog` SDK + `logd` daemon

**Status:** Accepted · 2026-06-14

## Context

DuneOS already has `klog` — a kernel-side ring buffer, the equivalent of
`dmesg`, read with the `klog` tool. It is deliberately kernel-only: driver
init, VFS mounts, the supervisor, panics.

Userspace had nothing shared. Apps that needed to record anything poked ad-hoc
files — `telnet_shell` wrote start-up errors to `/tmp/telnet.err` so a user
could `cat` them after a failed boot. That worked, but it doesn't generalise:
no convention for *where* logs live, no timestamps/levels, nothing bounding
growth, and `/tmp` is RAM-backed and lost on reboot.

We want the userspace counterpart of `klog`: a shared, file-backed log every
app can write to, that survives a reboot when possible, and that can never fill
the storage. The CardPuter has no PSRAM, so a RAM-resident log buffer is
expensive; and the internal flash (the `sysbin` LittleFS) is small and shared
with the app partition, so unbounded writes there are unacceptable.

## Decision

Three pieces, none of which touch the kernel ABI.

### 1. `dlog` — the SDK logger (`sdk/log/dlog.c`, `<duneos/dlog.h>`)

Pulled per-app like the regex engine ([036](036-regex-engine.md)):

```yaml
sources:
  - $SDK/log/dlog.c
permissions: 96          # FS_READ (32) | FS_WRITE (64)
```

API: `dlog_open(app_name)`, `dlog(level, fmt, …)` with `DLOGE/W/I/D` macros,
`dlog_close()`. Each line is `[<sec>.<ms>] <L> <app>: <message>` (monotonic
clock, level `E/W/I/D`).

Two design choices matter:

- **Backend by `stat("/sd")`.** The VFS only registers `/sd` when FatFS mounts,
  so a successful `stat("/sd")` means an SD card is present. `dlog` logs to
  `/sd/log/<app>.log` when it is (space, and spares the internal flash from
  wear), and falls back to `/log/<app>.log` on the LittleFS root otherwise. No
  kernel query, no new VFS — it rides the root-FS layout
  (`/`, `/sd`, `/tmp`, `/dev`).
- **Open-append-close per line.** `dlog` holds no fd across calls, so `logd`
  can rename/rotate the file underneath it at any moment without a race. The
  cost (an `open`/`close` per line) is irrelevant at log volumes. Buffers are
  on the stack — a captured app handing a static-BSS pointer to `write()` would
  trip the kernel's pointer validation.

### 2. `logd` — the housekeeping daemon (`apps/system/logd`)

Owns the active log dir and keeps it bounded, out of band so writers never
block:

- **per-file cap**: rotate `<app>.log` → `<app>.log.1`, one generation kept;
  the writer recreates `<app>.log` on its next line.
- **directory cap**: drop `.1` rotations oldest-first until under budget.

Caps are backend-aware: the tiny shared `sysbin` flash gets small budgets
(32 KiB file / 64 KiB dir), an SD card gets the MB range (128 KiB file / 4 MiB
dir) so logs keep real history. It scans on an interval (default 30 s) and
snapshots the directory listing before mutating it (never renames/unlinks while
a `readdir` iterator is live). Overridable via `/etc/logd/config.yaml`
(`file_cap_kb`, `dir_cap_kb`, `interval_s`); omit a key to keep the backend
default. Runs as an init service, `restart: always`.

**Kernel-log persistence.** When (and only when) an SD card is mounted, `logd`
also tails `/dev/kmsg` into `/sd/log/kernel.log` (it was `/dev/klog` before ADR 084). `/dev/kmsg` is a cursor — each
`read()` returns the next record — so holding the fd open
and draining each tick mirrors the kernel's dmesg ring (7680 B since RAM-03) into a real file
that survives reboot and grows well past the ring. It is just another managed
`*.log` (rotated, quota-bounded, readable via `logs kernel`). Persisting to the
small internal flash isn't worth the wear, so this is SD-only; the first drain
captures the boot history (the cursor opens at the oldest entry).

### 3. `logs` — the reader (`apps/system/bin/logs`)

The `dlog` counterpart of `klog`: `logs` lists the log files with sizes,
`logs <app>` prints one (`.log` optional). Resolves the same backend dir.

## Consequences

- Clean split: `klog` = kernel dmesg, `dlog`/`logs` = userspace syslog. No
  shared buffer, no kernel coupling.
- Logs persist across reboot whenever storage allows (SD, or flash) — crash
  post-mortems survive, unlike the old `/tmp` approach.
- Growth is bounded by `logd` regardless of how chatty apps are; the writer is
  decoupled from rotation, so a slow/dead `logd` only stops *housekeeping*, not
  logging (the per-file cap is then the only limit until it returns).
- `telnet_shell` is the first consumer — `/tmp/telnet.err` is gone, replaced by
  `dlog`/`logs telnet`.
- No `DUNEOS_ABI_VERSION` bump: everything is userspace + existing exports.

## Addendum — flash-safe logging and the call-site audit (TEMBED-UI-02)

On a board with no SD card `dlog()` writes to `/log` on the internal flash, one open-append-close per line. The launcher is relaunched after every app and logged one line per eight frames, so navigating wore the flash. `dlog_sd()` (macros `DLOGI_SD`, `DLOGD_SD`, `DLOGW_SD`) is `dlog()` behind a test of `dlog_on_sd`, set by `dlog_open()`: a macro, so on a board with no card the call evaluates nothing and opens nothing, and `dlog.c` itself grows by a few bytes only (the sysbin has no room for more). The launcher uses it for every INFO line and for anything inside a per-frame function; `test_tembed_ui_02_launcher.py` fails a plain `DLOGI`/`DLOGD` in `launcher.c` or any plain `dlog` in a per-frame function. Plain `dlog()` keeps its `/log` fallback for every other caller, and warnings and errors outside a frame keep it.

Every `dlog`/`DLOG*` call site in `apps/` (the launcher's are covered above):

| Call sites | Class |
| --- | --- |
| `battery_pub` (3), `telnet_shell` (4), `kb_iomatrix` (3), `battery_daemon` (5), `iconcache` start and end (4) | once per run |
| `settings`, `radar`, `snake`: the `gfx_describe` line | once per run |
| `iconcache`: one warning per app or icon it cannot read or render (3) | once per icon, once per run |
| `wifi_daemon`: scan, survey, connect, sntp, `JOIN`, `disconnect`, `reconnect`, unknown command, known-network count (19) | per user event or per connection event |
| `wifi_daemon`: "no known network in range, retry in N s" | periodic, rate-limited: written only while the backoff is below `MAX_BACKOFF_S` (60 s): the 5, 10, 20 and 40 s steps, then silent |
| `wifi_daemon`: "link lost" | per connection event |

No call site in `apps/` writes per frame. `logd` only mentions `dlog()` in comments.

## Alternatives considered

- **Dedicated RAM `logfs` VFS (dmesg-for-userspace).** Zero flash wear, but
  costs the scarce no-PSRAM RAM and is lost on reboot, and is a new kernel VFS
  with subdir support to write. Rejected for an MCU that wants persistence.
- **A `/var/log` redirect VFS** for a literal POSIX path independent of the
  SD/flash choice. A passthrough VFS must track fd mappings — non-trivial and
  fiddly — for cosmetics. Rejected: a real browsable dir (`/sd/log` or `/log`)
  plus the `logs` tool is honest and lighter.
- **Daemon in the write path (apps send lines to `logd` over IPC).** More
  central control, but makes `logd` a logging bottleneck and a single point of
  failure. Rejected: housekeeping belongs out of band (like `logrotate`), not
  in every `write`.

## Addendum 2026-12-23: `syslogd`, the syslog line, and no log on flash

- **`logd` is `syslogd`** ([ADR 083](083-linux-userland-names-and-formats.md)): BusyBox's flags (`-O FILE`, `-s SIZE`, `-b N`, `-n`) and a subset of `/etc/syslog.conf` (override `/data/syslogd/syslog.conf`). It drains `/dev/kmsg` into `/var/log` files by the rules, stamps each line with the time of the read (every 30 s), and rotates the files its rules write. The YAML keys of `logd` are refused with a hint at the flags; any other construct outside the subset is refused with one message naming the line.
- **Line format.** `Mmm dd hh:mm:ss <host> <tag>[<pid>]: <msg>`, built by `sdk/log/logfmt.c` for `dlog` and `syslogd` alike; `<host>` is the first word of `/etc/hostname`, else `duneos`.
- **One root, and it is the card.** Every writer uses `/sd/var/log`. **No log is ever written to the internal flash**: the former `/log` fallback is gone, because past one chunk each line costs about one flash erase. Without a card `dlog` sends warnings and errors to the kernel ring (read with `klog`) and drops info lines; `syslogd` idles. `logread` reads `/sd/var/log`.
- **Who writes where.** An app that logs through `dlog` with a card writes its own `/sd/var/log/<app>.log` whether `syslogd` runs or not, and rotates it itself at 64 KiB to `<app>.log.0`. The resident daemons (`wpa_supplicant`, `ntpd`, `kb_iomatrix`, `iconcache`) link `dlog_ring.c` instead: a Linux daemon hands its lines to syslog and leaves the file to `syslogd`, so they send warnings and errors to the kernel ring (`/dev/kmsg`, tagged with their name) and drop every other line. They keep no file of their own and `dlog.c`'s formatter and rotation (about 1000 B) stay out of their images; `syslogd` copies the ring to the card by `syslog.conf`, and without a card or without `syslogd` the ring is what `logread` shows. Info lines never enter the ring, which keeps room for panic output.
- **Bounded repeats.** A repeating fault (connect, scan, clock sync) is logged three times until the next success, whatever the destination.
- **Named deviation: no `/dev/log`.** Linux's is an `AF_UNIX` datagram socket and DuneOS has no `AF_UNIX`; a device node would add a kernel driver and a ring in internal RAM. Apps keep writing through `dlog`. Revisited with the kernel log node.
