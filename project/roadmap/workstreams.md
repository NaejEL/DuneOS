# Roadmap — workstreams

Open workstreams of the former single-file `ROADMAP.md` (SCRIPT, POSIX, DOC-IN-DEPTH, Phase 25.9 and Phase 25.10), moved with their text unchanged. The front page [`ROADMAP.md`](../../ROADMAP.md) lists them under "Later".

### SCRIPT — scripting on the board 🔵 OPEN (owner, 2026-12-14)

The shell already interprets a useful subset of `sh` ([ADR 037](../../docs/adr/037-shell-scripting.md)), in all three shells (`shell_core`). It has variables, quoting, `;` `&&` `||`, `if`/`elif`/`else`, `for`, `while`, `break`/`continue`, `$(cmd)`, `$((expr))`, `test`/`[ ]`, and `source FILE`; `tests/board/scripts/selftest.sh` is an example. A full `bash` or `ash` is out of reach: both assume `fork()`, and there is no MMU. What follows makes the existing interpreter a real script language, then adds a light general-purpose language for what `sh` does badly.

- [~] **SCRIPT-01 — Finish the `sh` subset** (`specs/SPEC-script-01.md`, [ADR 037](../../docs/adr/037-shell-scripting.md) addendum). Delivered on the host and build gates (`test_shell_complete`, `test_shell_script`, `test_shell_script01.py`):
  - positional parameters (`$1`…`$9`, `$#`, `$@`, `shift`);
  - functions (`name() { …; }`, `local`, `return`);
  - `case … esac`;
  - line continuation `\<newline>`;
  - interactive multi-line blocks (the `> ` prompt), in the four `shell_core` shells and `g_shell`;
  - a script runnable by name: `script.sh args`, found on the same `/bin` → `/sd/bin` → `/sd/apps` path as `run`.

  This lives in `shell_core`, which is already resident, but app text is RAM on the CardPuter: `usb_shell` exec grew by 4.8 KB, its data by 656 B, and its 11264 B stack did not change (the frame sum of the deepest path is 10656 B, [ADR 037](../../docs/adr/037-shell-scripting.md)). Open, board-only (LEG-37): the checklist of `specs/SPEC-script-01.md` AC22 ([Pending board runs](board-runs-pending.md)).
- [~] **SCRIPT-04 - Concurrency without `fork()`: `&`, `jobs`, `wait`, subshells, and the interpreter as `/bin/sh`** (`specs/SPEC-script-04.md` revision 4, [ADR 074](../../docs/adr/074-script-interpreter-is-a-bin.md), [037](../../docs/adr/037-shell-scripting.md) and [059](../../docs/adr/059-shell-spawn-and-wait.md) addenda). Delivered on the host and build gates, a PSRAM-board capability (owner, 2026-12-18): the interpreter is `/bin/sh` and a board with PSRAM runs a thin line runner that hands it every scripting line (`usb_shell` 19508 to 15032 B, stack 6656 B on the T-Embed); a board without PSRAM keeps the SCRIPT-01 shell byte-for-byte (the CardPuter `.dap` are identical to `main`'s) and ships no `sh`. Command words with a `/` run an app by path; `cmd | cmd &` runs children as jobs. **Open:** the T-Embed board run ([Pending board runs](board-runs-pending.md)).
- [ ] **SHELL-BG-02 — `for ...; do ...; done &` runs in the foreground.** Found by a board script of HAL-LL-01 (an I2C loop that was to be cut by a reboot): in the resident shell of a board without PSRAM the loop prints everything before `[exit 0]`, so no script step can reset the board in the middle of it. A single external command (`cmd &`) does go to the background. The loop with `&` must be refused with a message, or work as in Linux (a job); either way a script cannot be left believing it started one. Not fixed in the HAL-LL-01 lot; `tests/board/hal-ll-i2c-reset-mid.py` cuts a transfer through the serial line's RTS instead.
- [ ] **SCRIPT-02 — A light embeddable language as a `.dap`, sized for the no-PSRAM CardPuter.** Candidates to measure, not chosen yet:
  - **Berry**, designed for MCUs and shipped on ESP32 by Tasmota; its authors claim a ROM footprint in the tens of KiB and a few KiB of RAM at start;
  - **Lua 5.4**, whose minimal heap is several tens of KiB and probably too much at the shell's ~55 KB free.

  The decision is an ADR after a measurement on the CardPuter: interpreter `.dap` size, RAM at start, and RAM for a 50-line script. The language talks to DuneOS through `/dev` and libdune ([ADR 019](../../docs/adr/019-linux-device-interface-semantics.md)).
- [ ] **SCRIPT-03 — MicroPython on PSRAM boards** ([ADR 035](../../docs/adr/035-micropython-app.md), proposed). This is the heavyweight option, with the T-Embed as its first board. It stays gated by `requires: {psram: true}` ([ADR 045](../../docs/adr/045-manifest-requires.md)).
### POSIX — a measured, wider POSIX surface 🟣 MAJOR (owner, 2026-12-14)

DuneOS promises "standard POSIX C" for apps (§1, §2). That promise is unmeasured today. The kernel export table (`symbols.c`) holds about 100 names. The rest of an app's libc comes from what libdune defines inside the app (ADR 046). LOADER-01 showed the cost of that gap: `strpbrk`, `strcasecmp`, `memchr`, `fprintf`/`stderr` were all missing, and three in-tree apps had been loading with calls to address 0. Missing as well: `pthread_cond_*`, `getenv`/`setenv`, signals, `time()`/`localtime`/`strftime`, `qsort`/`bsearch`, `strtok_r`, ctype, `opendir` family coverage, and processes.

The target is a **named profile, not "POSIX" in general**. IEEE 1003.13 defines realtime profiles for exactly this class of system: **PSE51** (minimal: one process, threads, no filesystem), **PSE52** (adds a filesystem) and PSE53 (adds networking and multiple processes). NuttX and Zephyr measure themselves against them. The owner decided on 2026-12-15 that the target is **PSE52, extended with BSD sockets and `posix_spawn`, and extended by need**. PSE53 is not the target: its process model needs `fork()` and `exec`, which a system without an MMU cannot have. DuneOS answers them with `posix_spawn` (POSIX-05, which shares its design with SCRIPT-04) and the inventory measures coverage of that target without claiming conformance.

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](../../docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: _(detail: the spec's "Roadmap record")_
- [x] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ctype.h`, `stdlib` `qsort`/`bsearch`/`strto*`, `strtok_r`, `snprintf` family) compile into each app from the toolchain's libc or a vendored subset, instead of being exported one by one. [detail](../roadmap-archive.md#r-020)
- [x] **POSIX-03 — Threads and time, complete.**
  - The `pthread_cond_*` family, `pthread_once`, `pthread_key_*` (TLS), `pthread_attr_*` (stack size), and `sem_timedwait`.
  - `time`, `localtime_r`, `gmtime_r`, `strftime`, `mktime`, and `clock_nanosleep`.
  - App threading stays on ESP-IDF's pthreads through the export table, not on the OSAL ([ADR 050](../../docs/adr/050-osal-boundary.md) addendum); the DuneOS logic is host-tested (`test_posix_time`, `test_posix_keys`, `test_api_layout`).
  - Slice A (`specs/SPEC-posix-03-threads-and-time.md`) is delivered on the host and build gates, ABI 10: cond vars with a monotonic clock, rwlocks, once, app-side keys, attributes, `sem_timedwait`, `clock_nanosleep`, `clock_settime`, `time`/`gmtime_r`/`difftime`, safe points in every blocking wait, `pthread_exit` on the main task. Open: its board run ([Pending board runs](board-runs-pending.md), AC14-AC17), the Q4 follow-up (sync objects an instance leaves behind), 
  - Slice B is delivered on the host and build gates, no export: `localtime(_r)`, `mktime`, `timegm`, `strftime`, `tzset`, `asctime(_r)`, `ctime(_r)` link into the app; TZ from `getenv`, UTC by default. Open: its board checks ([Pending board runs](board-runs-pending.md), AC14 check 15 and the calendar lines).
- [x] **POSIX-04 — Environment and signals, minimal.** Delivered on the host and build gates (`specs/SPEC-posix-04-env-and-signals.md`, ADR 064), ABI 10: app-owned environment inherited at spawn, `signal`/`sigaction`/`raise`/`abort`/`kill`/`pause`, delivery at safe points, `libdune` `__retarget_lock_*` layer (reused by POSIX-03 slice B). Open: its board run ([Pending board runs](board-runs-pending.md), AC12-AC14).
- [x] **POSIX-05 — Processes the nommu way.** Delivered on the host and build gates (`specs/SPEC-posix-05-spawn-and-wait.md`, ADR 066), ABI 10: one pid space, `posix_spawn(p)` on the foreground-child primitive, file actions as per-child routes for fds 0 to 2, `waitpid`/`wait` with the status decided by how the child ended, `getpid`/`getppid`, `exit`/`_exit`/`_Exit`. Shares its design with SCRIPT-04. Open: its board run ([Pending board runs](board-runs-pending.md), AC13).
- [x] **POSIX-06 — Sockets.** Delivered on the host and build gates (`specs/SPEC-posix-06-sockets.md`, ADR 013 addendum), ABI 10: standard header names for apps, `getsockname`, `getpeername`, `sendmsg`, `recvmsg`, `gai_strerror`, `inet_ntoa`, blocking socket calls as safe points, buffer checks, `getaddrinfo` lists freed at reap. Open: its board run ([Pending board runs](board-runs-pending.md), AC12).
- [~] **WIFI-AP-01 — A soft access point, a DHCP server and an SDK HTTP server** ([spec](../../specs/SPEC-wifi-ap-01-soft-ap.md), [ADR 013](../../docs/adr/013-network-architecture.md) addendum). Delivered on the host and build gates, **ABI 12**: `duneos_wifi_ap_start/stop/status/clients` (`NET`), the HAL soft-AP calls and the `hal_lwip_dhcps_*` seam, a new AP netif (192.168.4.1/24, pool .2 to .9, no router or DNS, never the default route), the owner reap in the supervisor, a RAM pre-flight, credentials kept in RAM, `sdk/net/httpd.c`, `psk_file.c` and `apps/user/ap_smoke`. The ESP32-C6 companion answers `ENOTSUP`. Board runs open ([Pending board runs](board-runs-pending.md)): LEG-37 on both boards, a phone joining `ap_smoke` and loading `/` (AC25), the PSK never in a log (AC26), and the measured RAM floor of the pre-flight (AC23, 16 KiB is a placeholder).
- [~] **POSIX-07 — A conformance suite that runs.** Delivered on the host and build gates ([spec](../../specs/SPEC-posix-07-conformance-suite.md)), ABI unchanged: an in-house suite (`apps/user/posix_suite/`, 26 apps, no code from the Open POSIX Test Suite, which is GPL-2.0-only) for the inventory's PSE52 + sockets + spawn interfaces; every kernel and libdune row is named by a case and every libc header by one, the same sources run on the host as an oracle (`make -C tests/host test`), `tests/board/posix-suite.yaml` runs them on a board, and `dbt posix --record` feeds the per-board outcomes into the POSIX-01 table (a failing case turns `provided` into `partial`, a result never upgrades). Board runs on the CardPuter and the T-Embed open ([Pending board runs](board-runs-pending.md)); `[x]` when `tools/dbt/posix_results.json` holds both.

Order: POSIX-01 first, so every later item closes a measured gap. Then POSIX-02, which removes the class of bug LOADER-01 found. POSIX-03 to POSIX-05 follow by need. Any change to the export table follows the ABI rules (`DUNEOS_ABI_VERSION`).

### DOC-IN-DEPTH — the exhaustive reference wiki 🔵 OPEN

**Two tiers, not one.** The public-launch documentation overhaul (2026-12) delivered the *grands
axes*: a solid onboarding wiki — user guide, SDK (graphics / UI / input / sensors / manifest), the
`dbt` build system (overview / images / testing), and kernel & contributing — enough that someone
can use a device, write an app, or start on the kernel without reading the source. That tier is
deliberately **not** exhaustive: it explains the shape, not every symbol.

This phase is the second tier: the **line-by-line reference**. A deep section under the wiki, with
far more pages and nested subsections, documenting the project at the granularity the onboarding
pages intentionally skip:

- **SDK reference** — one page per library and, where it earns it, per public function: full
  signatures, every parameter, error returns, call-order constraints, worked examples.
- **Driver reference** — one page per `drv_*`: the device-node contract, every `ioctl`, the
  `read`/`write` payload layout, the `board.yaml` keys that drive it.
- **Kernel reference** — per-subsystem deep dives (supervisor slot state machine, loader
  relocation by arch, VFS/devfs internals, the ABI symbol table) keyed to the source.
- **dbt reference** — per-module (`builder`, `flashimg`, `system`, `bspgen`, `boardgen`,
  `toolchain/*`): data flow, every flag, extension points.

**Shape.** It is a *reference* layer beneath the onboarding wiki, not a rewrite of it — the
onboarding page links down into the reference, the reference links back up for context. Built
**incrementally**: a library, driver or subsystem earns its reference page when it stabilises or
when someone needs it, not in one sprint. Candidate home: a `Reference` nav section (or a separate
MkDocs instance if the page count outgrows one nav tree). Keep it honest — a reference page that
drifts from the source is worse than none, so each lands with the code it documents (the
"keep docs in sync" rule already in `CLAUDE.md`).

---

### Phase 25.9 — Config layering: get `sdkconfig.defaults` out of the root 🔵 OPPORTUNISTIC

**Not a milestone. Do it in slices, whenever a phase already touches a config line** — the point is
to arrive at Phase 26 with less to untangle, not to spend a sprint here.

`sdkconfig.defaults` holds 28 `CONFIG_*` lines at the repository root, and every board pays all of
them. That was fine while every target was an ESP32. It stops being fine for two reasons, and
[ADR 040](../../docs/adr/040-config-layering.md) records the rule:

- **A value can be a project policy or a board measurement, and the two do not belong together.**
  LEG-37 is the worked example: `main_task_stack` is a per-board figure measured on hardware (the
  CardPuter peaks at 3764 B where ESP-IDF defaults to 3584; an `esp32c3` will not need the same
  number, because RISC-V does not spill a register window per call frame the way Xtensa does), while
  `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` is a policy that should hold everywhere. It is not free —
  ESP-IDF's Kconfig help states the usable stack "decreases by up to 60 bytes" per task — but the cost
  is uniform across boards rather than derived from any one of them, which is what puts it at the root.
  Putting the first at the root makes every board pay one board's maximum.
- **`sdkconfig.defaults` is an ESP-IDF artefact.** RP2040 (Phase 29) has no such file, and neither
  will the Linux simulator that Phase 26's `pthread_osal.c` unblocks. Anything expressed only as a
  Kconfig symbol has to be re-expressed for each new SDK; anything expressed in `board.yaml` is
  translated by the generator, which is the shape [ADR 015](../../docs/adr/015-declarative-driven-architecture.md)
  already established for `console:`, `psram:` and `qemu:`.

**Rough shape of the sort** (28 lines today: 12 `ESP_*`, 7 `LWIP_*`, 3 `FREERTOS_*`, 2 `VFS_*`,
2 `FATFS_*`, 1 `LOG_*`, 1 `DUNEOS_*`). Each line lands in exactly one of:

| Where | What | Example |
|---|---|---|
| root — **policy** | true for every board; any cost is uniform, not derived from one target | stack-overflow watchpoint, log level |
| `board.yaml` — **measurement or capability** | a number derived from *this* board, or a peripheral it has | `main_task_stack`, PSRAM, console, SD |
| `arch.cmake` — **architecture** | true for an ISA/SDK family, not for one board | anything conditioned on Xtensa vs RISC-V |
| delete | inherited, no longer justified by anything | to be found by reading each line's history |

**How to make progress without a sprint**: when a phase edits a `CONFIG_*` line for its own reasons,
classify it and move it then. Do not migrate lines nobody is touching — an untested move is worse
than a misplaced line, since the failure mode is a board that silently loses a setting.

**What this buys Phase 26**: the OSAL has to answer "what is target-specific?" for every primitive it
abstracts. Every line already sorted is one fewer to sort under the pressure of a rewrite, and the
`board.yaml` ones are the ones that survive the arrival of a second SDK unchanged.

---

### Phase 25.10 — Distribution model: reaching a board somebody already owns 🔵 OPEN QUESTION

**No arbitration and no ADR in this phase.** Two candidate routes are recorded here so the
constraint is visible before Phase 26 starts moving code around the boot path. Choosing one, both,
or neither is a later decision.

**Context.** The ESP32 community installs firmware through launchers (M5Launcher, Bruce,
M5Stack-SD-Updater). They copy a `.bin` from the SD card into an OTA app slot, set the boot
partition and reboot. Two facts follow, and they are what the routes below split on: what a launcher
writes is the **app image alone**, and **the partition table stays the launcher's** — our
`partitions.csv` is never flashed. So `sysbin` and `userdata` do not exist under a launcher, and
today that is a dead boot: `duneos_vfs_mount_flash()` is the first thing `duneos_vfs_init()` does
and its failure is fatal (`vfs.c:394`), so `main.c:112` goes straight to `kernel_idle()` — **before**
the SD is even mounted (`vfs.c:405`). Not a degraded boot: no `/init.yaml`, no `/bin`, no SD, no
`.dap`.

**Route A — launcher-compatible (SD-only boot).** Ship `DuneOS.bin` as something a launcher can
start. What it costs:

- Make the flash mount **non-fatal** and add an SD-only boot path (init from `/sd/init.yaml`, apps
  from `/sd/apps`). This is the real change: it makes "flash-first, fatal if absent" conditional,
  and that is a boot invariant, not a detail.
- `duneos_vfs_provision_flash()` (firmware-embedded blobs → `/bin`) has nowhere to write. Either it
  targets the SD or the SD image has to ship those apps.
- No `userdata` partition → nothing survives a reflash (wifi `known.yaml`, scores, prefs need an SD
  fallback or disappear).
- Fit inside the launcher's app slot (`factory` is `0x180000` today — probably fine, to be checked
  per launcher).
- A way **back** to the launcher (`esp_ota_set_boot_partition()` on a key combo), otherwise the user
  is stuck in DuneOS. Ties into Phase 24.7's hold-key work.
- Console/USB: TinyUSB takes the USB back from the launcher; behaviour to be checked, not assumed.

Value: "try DuneOS without overwriting your Cardputer" — the cheapest possible first contact for
somebody who already owns the board.

**Route B — full-image install.** One artefact (bootloader + partition table + app + `sysbin`
image) flashed with esptool or M5Burner. This is the honest shape for an OS: it takes the device
over, table included, and every invariant holds unchanged. `dbt system flash` today builds and flashes
**only** the `sysbin` LittleFS image, so what is missing is the merge into a single distributable
`.bin`, a documented one-liner, a release artefact, and possibly an M5Burner entry.
**Delivered by RELEASE-01:** `dbt release --profile <p>` writes the merged `.bin` (flashed at offset 0
with esptool), an ESP Web Tools `manifest.json` and the `.dap` catalogue
([`specs/SPEC-release-01-version-and-dbt-release.md`](../../specs/SPEC-release-01-version-and-dbt-release.md)).
**Delivered by RELEASE-02** ([spec](../../specs/SPEC-release-02-online-flash.md)): the tag-triggered workflow, the GitHub Release and the web flasher page. First tag `v0.5.0` pushed 2026-12-14 (pre-release). The next tag follows the ABI at tag time (`main` is ABI 7, `0.7.0`, on 2026-12-16).

**Open questions, deliberately unanswered here:**

- Are both wanted, or does B make A a distraction?
- If A: build variant (`board.yaml` → `boot: sd_only`?) or runtime fallback on a missing `sysbin`?
- Does relaxing the flash-first invariant need an ADR before any code?
- Ordering: Phase 26 does not touch `vfs.c`'s mount logic, but **Phase 27 rewrites the VFS
  wholesale**. Doing Route A before 27 may mean writing the SD-only path twice.


**ESP-IDF v6.1.1 trial (2026-12-17, closed):** DuneOS builds unchanged against ESP-IDF v6.1.1 (same GCC 15.2.0 and PicoLibc 1.8.10); the one breakage is dbt's version gate, which accepts only 6.0. Images grow about 3.2 % (+34 KB flash), nothing ran on a board, internal RAM headroom unmeasured. The project stays on v6.0.1; moving needs a board run and a RAM measurement first. Details: [idf-6.1.1-trial.md](../idf-6.1.1-trial.md).
