# DuneOS Roadmap

Single roadmap. Merged 2026-09-06 from `ROADMAP_v2.md` (the phase plan) and `ROADMAP-legacy.md`
(the 2026-09 legacy audit). Both files are deleted; this one replaces them.

**Two vocabularies, deliberately kept apart.** A **phase** is a design decision about what DuneOS
becomes next. A **LEG finding** is an audit observation about what the repository already is and
should not be. They are not interchangeable and are never merged into one another: phases are the
backbone (§4 delivered, §6 next), the audit debt has its own section with its own milestones (§5),
sitting between them.

## 1. The Manifesto

NuttX and Zephyr offer incredible POSIX conformance, but at the price of a brutal learning curve (Kconfig hell, complex Device Trees). DuneOS aims for the Sweet Spot: the power of a POSIX RTOS with the smooth developer experience (DX) of a console like the Playdate or the Flipper Zero.

The user must never have to touch CMake or the kernel internals. A single YAML file and some C code must be enough to compile, link and dynamically deploy an application on any supported hardware.

---

## 2. POC legacy (Phases 1 to 24 validated, residual debt addressed by 26-27)

DuneOS is no longer just an idea — the foundations are proven on ESP32-S3 (M5Stack CardPuter, LilyGo T-Embed CC1101, ESP32-S3-DevKitC):

- **Execution and ABI**: working Xtensa ELF loader (ET_REL) (load/run/unload cycle, complete Xtensa relocations). ABI v3: typed `duneos_api_t` dispatch table injected into `__duneos_api_ptr` by the loader — O(1) resolution.
- **VFS and devices**: `/` (LittleFS on the `sysbin` partition — the flash filesystem **is** the
  root, `vfs.c:42` `FLASH_MOUNT_POINT ""`; there is no `/flash` prefix), `/sd` (optional FatFS),
  `/tmp` (tmpfs), `/dev/uart0`, `/dev/klog`, `/dev/gpiochip0`, `/dev/i2c-0`, `/dev/spi-1`, `/dev/disp0`, `/dev/fb0` (PSRAM boards), `/dev/input/event0`, `/dev/raw80211`, `/dev/ttyUSB0`, `/dev/battery0`.
- **Display**: `/dev/disp0` streaming driver (all boards) + `/dev/fb0` PSRAM back-buffer (T-Embed). `libgfx` (`sdk/display/gfx.c`) selects the backend dynamically at runtime (`/dev/fb0` if available, `/dev/disp0` fallback).
- **USB**: composite TinyUSB MSC + CDC on OTG boards; `/dev/ttyUSB0` exposed through `drv_usb_cdc.c`; klog redirected to CDC at runtime.
- **Userspace**: `libdune.a` (6 sources: ptr, fs, mem, thread, time, sys) — PicoLibc + ABI v3 dispatch. Lets apps write standard POSIX C.
- **Ecosystem**: modular shell (`apps/system/usb_shell/` + `apps/system/shell_core/`, builtins + 30 commands in `apps/system/bin/`), tooling (`dbt` package + Textual TUI + toolchain plugins), init system (`boards/<board>/init.yaml` flashed into sysbin + optional `/sd/init.yaml`), restart policies.
- **Networking**: WiFi daemon, `duneos_netif_wait_ip()`, raw 802.11 frame injection (`/dev/raw80211`), complete BSD socket exports, `apps/system/bin/ifconfig` + `ping`.
- **Hardening (Phase 20 partial)**: per-app heap pool (ESP-IDF `multi_heap`, TLSF underneath), per-slot Task WDT, per-app Xtensa exception handler (clean kill without a kernel reboot), syscall pointer validation (`check_user_ptr` + `check_app_writable_ptr`), FreeRTOS stack canary
  (`sdkconfig.defaults:30` `CONFIG_FREERTOS_CHECK_STACKOVERFLOW_CANARY=y` +
  `osal_freertos.c` `vApplicationStackOverflowHook`, which calls the supervisor's handler). Both remaining items are delivered on the host/build gates, board runs open: the app pool's ownership
  (TLSF-01) and the pool for captured runs (TLSF-02).
- **DHI (Phase 24)**: 6 pure HAL headers (`hal_uart.h`, `hal_gpio.h`, `hal_i2c.h`, `hal_spi.h`, `hal_adc.h`, `hal_time.h`), Xtensa implementations in `arch/xtensa_esp32s3/hal/`, HW drivers delegating to the HAL, `arch.cmake` self-selection. Strict HAL scope; purging `esp_err_t` from the 4 core headers (`init.h`/`task.h`/`vfs.h`/`supervisor.h`) is spread over Phases 26-27 (as each underlying .c changes its API).

**V2 goal**: turn this POC, tightly coupled to ESP-IDF/FreeRTOS, into a genuine independent OS, secure without an MMU, with world-class tooling.

---

## 3. Target architecture

```text
DuneOS/
├── apps/
│   ├── system/           (Apps shipping with DuneOS: usb_shell, shell_core, wifi_daemon, bin/*)
│   └── user/             (Third-party apps / developer templates)
├── tools/                (modular dbt/, bspgen.py)
└── kernel/               (Pure kernel source)
    ├── arch/             (CPU-specific: context switch, MPU/PMP, exceptions)
    ├── boards/           (YAML configuration and generated headers)
    ├── osal/             (OS abstraction: threads, mutexes, FreeRTOS stubs)
    ├── vfs/              (native duneos_vfs, devfs)
    ├── drivers/          (DHI implementation: UART, I2C, SPI, TinyUSB)
    ├── loader/           (ELF loader, core dump generator)
    └── libdune/          (PicoLibc + static syscall stubs)
```

---

## 4. Phases — delivered and in progress

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 17 — Tooling DX (DX First) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 18 — libgfx (display portability) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 19 — Flash storage (boot without SD) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 20 — Memory hardening + technical debt 🟡 OPEN (TLSF-01 board runs)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 21 — dbt: multi-arch toolchain plugin ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 22 — Syscalls and PicoLibc migration ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 23 — The Flipper DX (USB device subsystem) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24 — DHI (DuneOS Hardware Interface) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.5 — Design decisions / ADR ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.7 — Safe boot & recovery 🟡 CODE COMPLETE, hardware validation open

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.8 — `<duneos/board.h>` auto-generated by dbt (ADR 015 Pattern 2) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.9.5 — Captured-app exit semantics (ADR 016) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.10 — libgfx streaming mode (frugal memory) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.11 — drv_spi multi-owner sharing (refcount per CS) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.12 — Aligning the device interfaces on Linux (ADR 019) 🟡 IN PROGRESS

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.13 — Reducing the app ELF section count (ADR 022) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.14 — Input portability: intents, not key codes 🟡 CODE COMPLETE, hardware validation open

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 24.9 — Kernel-side driver self-registration (ADR 015 Pattern 1) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 25 — dbt system (image recipes & verification) ✅

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

### Phase 25.6 — Demo apps + launcher icons 🟡 IN PROGRESS

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 4bis. Kernel runs from flash, not PSRAM — HIGH PRIORITY, measured (2026-11-13)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 4ter. Semantic duplication — all nine pairs closed (2026-11-11)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 4quater. No magic value in kernel or arch code — HIGH PRIORITY (2026-11-11)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 4quinquies. The manifest cannot say "not launchable" (2026-11-12)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 4sexies. Settings app — hardware-aware, read-only first (2026-12-08)

Moved to [project/roadmap/delivered.md](project/roadmap/delivered.md).

## 5. Technical debt — the 2026-09 legacy audit

The full record of the 2026-09 legacy audit (LEG-01 to LEG-41, STACK-01, TLSF-ARENA, with the
milestones, the bench write-up and the rejected findings) lives in the wiki page
[`project/legacy-audit.md`](project/legacy-audit.md). It moved out of this file to keep it under
the tracked-file size bound.

A LEG finding is an observation about what the repository already is. It is never merged into a
phase. Every row is DONE or FIXED except the three below, whose live status is tracked here.

### Open rows

| ID | Finding | Severity | Size | Depends on | Spec | Status |
|---|---|---|---|---|---|---|
| LEG-23 | No git tag across 213 commits, no VERSION and no CHANGELOG | minor | S | — | [specs/SPEC-release-01-version-and-dbt-release.md](specs/SPEC-release-01-version-and-dbt-release.md) | DONE — version source (`DUNEOS_VERSION_STRING`) and `CHANGELOG.md`; tag `v0.5.0` pushed 2026-12-14, GitHub pre-release with both boards' images |
| NET-STACK-01 | The socket layer hands lwIP its `api_msg` on the **calling task's stack** (`tcpip_api_call` from `vfs_socket.c` and lwIP's socket calls): a caller killed or timed out inside a socket call leaves the TCP/IP thread pointing at a dead stack, the same defect NET-CORE-01 removed from the netdev layer and the DHCP-server seam. | major | M | NET-CORE-01 | — | OPEN: recorded by NET-CORE-01 (`netdev_call` and `hal_lwip_dhcps.c` now use a driver-owned block and a sequence number); the socket layer keeps its own. |

| ID | Finding | Reason |
|---|---|---|
| TLSF-ARENA | The app arena's own `multi_heap` (`s_app_arena_heap`, `supervisor.c`) is registered with no lock, like the per-app pools were before TLSF-01. `duneos_supervisor_arena_alloc`/`_free` run from whichever task launches (init, a shell, a handoff) and from the supervisor's reap, so two launches, or a launch and a reap, can interleave on it | Confirmed by TLSF-01, out of its scope. Needs its own lock decision: the reap must never wait on a lock a killed task held |
| LEG-24 | `arch/riscv32/` had no `arch.cmake` and no `hal/` | Closed by PORT-P4-01: `arch.cmake` and `reloc/` exist; the portable HAL files are shared, no `hal/` needed (ADR 074). |

---

## 6. Phases — what comes next

### SCRIPT — scripting on the board 🔵 OPEN (owner, 2026-12-14)

The shell already interprets a useful subset of `sh` ([ADR 037](docs/adr/037-shell-scripting.md)), in all three shells (`shell_core`). It has variables, quoting, `;` `&&` `||`, `if`/`elif`/`else`, `for`, `while`, `break`/`continue`, `$(cmd)`, `$((expr))`, `test`/`[ ]`, and `source FILE`; `boards/m5stack-cardputer/etc/selftest.sh` is an example. A full `bash` or `ash` is out of reach: both assume `fork()`, and there is no MMU. What follows makes the existing interpreter a real script language, then adds a light general-purpose language for what `sh` does badly.

- [~] **SCRIPT-01 — Finish the `sh` subset** (`specs/SPEC-script-01.md`, [ADR 037](docs/adr/037-shell-scripting.md) addendum). Delivered on the host and build gates (`test_shell_complete`, `test_shell_script`, `test_shell_script01.py`):
  - positional parameters (`$1`…`$9`, `$#`, `$@`, `shift`);
  - functions (`name() { …; }`, `local`, `return`);
  - `case … esac`;
  - line continuation `\<newline>`;
  - interactive multi-line blocks (the `> ` prompt), in the four `shell_core` shells and `g_shell`;
  - a script runnable by name: `script.sh args`, found on the same `/bin` → `/sd/bin` → `/sd/apps` path as `run`.

  This lives in `shell_core`, which is already resident, but app text is RAM on the CardPuter: `usb_shell` exec grew by 4.8 KB, its data by 656 B, and its 11264 B stack did not change (the frame sum of the deepest path is 10656 B, [ADR 037](docs/adr/037-shell-scripting.md)). Open, board-only (LEG-37): the checklist of `specs/SPEC-script-01.md` AC22 (§6 "Pending board runs").
- [~] **SCRIPT-04 - Concurrency without `fork()`: `&`, `jobs`, `wait`, subshells, and the interpreter as `/bin/sh`** (`specs/SPEC-script-04.md` revision 4, [ADR 074](docs/adr/074-script-interpreter-is-a-bin.md), [037](docs/adr/037-shell-scripting.md) and [059](docs/adr/059-shell-spawn-and-wait.md) addenda). Delivered on the host and build gates, a PSRAM-board capability (owner, 2026-12-18): the interpreter is `/bin/sh` and a board with PSRAM runs a thin line runner that hands it every scripting line (`usb_shell` 19508 to 15032 B, stack 6656 B on the T-Embed); a board without PSRAM keeps the SCRIPT-01 shell byte-for-byte (the CardPuter `.dap` are identical to `main`'s) and ships no `sh`. Command words with a `/` run an app by path; `cmd | cmd &` runs children as jobs. **Open:** the T-Embed board run (§6).
- [ ] **SCRIPT-02 — A light embeddable language as a `.dap`, sized for the no-PSRAM CardPuter.** Candidates to measure, not chosen yet:
  - **Berry**, designed for MCUs and shipped on ESP32 by Tasmota; its authors claim a ROM footprint in the tens of KiB and a few KiB of RAM at start;
  - **Lua 5.4**, whose minimal heap is several tens of KiB and probably too much at the shell's ~55 KB free.

  The decision is an ADR after a measurement on the CardPuter: interpreter `.dap` size, RAM at start, and RAM for a 50-line script. The language talks to DuneOS through `/dev` and libdune ([ADR 019](docs/adr/019-linux-device-interface-semantics.md)).
- [ ] **SCRIPT-03 — MicroPython on PSRAM boards** ([ADR 035](docs/adr/035-micropython-app.md), proposed). This is the heavyweight option, with the T-Embed as its first board. It stays gated by `requires: {psram: true}` ([ADR 045](docs/adr/045-manifest-requires.md)).
### POSIX — a measured, wider POSIX surface 🟣 MAJOR (owner, 2026-12-14)

DuneOS promises "standard POSIX C" for apps (§1, §2). That promise is unmeasured today. The kernel export table (`symbols.c`) holds about 100 names. The rest of an app's libc comes from what libdune defines inside the app (ADR 046). LOADER-01 showed the cost of that gap: `strpbrk`, `strcasecmp`, `memchr`, `fprintf`/`stderr` were all missing, and three in-tree apps had been loading with calls to address 0. Missing as well: `pthread_cond_*`, `getenv`/`setenv`, signals, `time()`/`localtime`/`strftime`, `qsort`/`bsearch`, `strtok_r`, ctype, `opendir` family coverage, and processes.

The target is a **named profile, not "POSIX" in general**. IEEE 1003.13 defines realtime profiles for exactly this class of system: **PSE51** (minimal: one process, threads, no filesystem), **PSE52** (adds a filesystem) and PSE53 (adds networking and multiple processes). NuttX and Zephyr measure themselves against them. The owner decided on 2026-12-15 that the target is **PSE52, extended with BSD sockets and `posix_spawn`, and extended by need**. PSE53 is not the target: its process model needs `fork()` and `exec`, which a system without an MMU cannot have. DuneOS answers them with `posix_spawn` (POSIX-05, which shares its design with SCRIPT-04) and the inventory measures coverage of that target without claiming conformance.

- [x] **POSIX-01 — Conformance inventory, generated** ([`docs/dev/posix-conformance.md`](docs/dev/posix-conformance.md), `dbt posix`). Check every PSE52 + sockets + spawn interface against what an app can actually link and call: _(detail: the spec's "Roadmap record")_
- [x] **POSIX-02 — Pure libc in the app, not in the ABI.** Pure functions (`string.h`, `ctype.h`, `stdlib` `qsort`/`bsearch`/`strto*`, `strtok_r`, `snprintf` family) compile into each app from the toolchain's libc or a vendored subset, instead of being exported one by one. [detail](project/roadmap-archive.md#r-020)
- [x] **POSIX-03 — Threads and time, complete.**
  - The `pthread_cond_*` family, `pthread_once`, `pthread_key_*` (TLS), `pthread_attr_*` (stack size), and `sem_timedwait`.
  - `time`, `localtime_r`, `gmtime_r`, `strftime`, `mktime`, and `clock_nanosleep`.
  - App threading stays on ESP-IDF's pthreads through the export table, not on the OSAL ([ADR 050](docs/adr/050-osal-boundary.md) addendum); the DuneOS logic is host-tested (`test_posix_time`, `test_posix_keys`, `test_api_layout`).
  - Slice A (`specs/SPEC-posix-03-threads-and-time.md`) is delivered on the host and build gates, ABI 10: cond vars with a monotonic clock, rwlocks, once, app-side keys, attributes, `sem_timedwait`, `clock_nanosleep`, `clock_settime`, `time`/`gmtime_r`/`difftime`, safe points in every blocking wait, `pthread_exit` on the main task. Open: its board run (§6, AC14-AC17), the Q4 follow-up (sync objects an instance leaves behind), 
  - Slice B is delivered on the host and build gates, no export: `localtime(_r)`, `mktime`, `timegm`, `strftime`, `tzset`, `asctime(_r)`, `ctime(_r)` link into the app; TZ from `getenv`, UTC by default. Open: its board checks (§6, AC14 check 15 and the calendar lines).
- [x] **POSIX-04 — Environment and signals, minimal.** Delivered on the host and build gates (`specs/SPEC-posix-04-env-and-signals.md`, ADR 064), ABI 10: app-owned environment inherited at spawn, `signal`/`sigaction`/`raise`/`abort`/`kill`/`pause`, delivery at safe points, `libdune` `__retarget_lock_*` layer (reused by POSIX-03 slice B). Open: its board run (§6, AC12-AC14).
- [x] **POSIX-05 — Processes the nommu way.** Delivered on the host and build gates (`specs/SPEC-posix-05-spawn-and-wait.md`, ADR 066), ABI 10: one pid space, `posix_spawn(p)` on the foreground-child primitive, file actions as per-child routes for fds 0 to 2, `waitpid`/`wait` with the status decided by how the child ended, `getpid`/`getppid`, `exit`/`_exit`/`_Exit`. Shares its design with SCRIPT-04. Open: its board run (§6, AC13).
- [x] **POSIX-06 — Sockets.** Delivered on the host and build gates (`specs/SPEC-posix-06-sockets.md`, ADR 013 addendum), ABI 10: standard header names for apps, `getsockname`, `getpeername`, `sendmsg`, `recvmsg`, `gai_strerror`, `inet_ntoa`, blocking socket calls as safe points, buffer checks, `getaddrinfo` lists freed at reap. Open: its board run (§6, AC12).
- [~] **WIFI-AP-01 — A soft access point, a DHCP server and an SDK HTTP server** ([spec](specs/SPEC-wifi-ap-01-soft-ap.md), [ADR 013](docs/adr/013-network-architecture.md) addendum). Delivered on the host and build gates, **ABI 12**: `duneos_wifi_ap_start/stop/status/clients` (`NET`), the HAL soft-AP calls and the `hal_lwip_dhcps_*` seam, a new AP netif (192.168.4.1/24, pool .2 to .9, no router or DNS, never the default route), the owner reap in the supervisor, a RAM pre-flight, credentials kept in RAM, `sdk/net/httpd.c`, `psk_file.c` and `apps/user/ap_smoke`. The ESP32-C6 companion answers `ENOTSUP`. Board runs open (§6 "Pending board runs"): LEG-37 on both boards, a phone joining `ap_smoke` and loading `/` (AC25), the PSK never in a log (AC26), and the measured RAM floor of the pre-flight (AC23, 16 KiB is a placeholder).
- [~] **POSIX-07 — A conformance suite that runs.** Delivered on the host and build gates ([spec](specs/SPEC-posix-07-conformance-suite.md)), ABI unchanged: an in-house suite (`apps/user/posix_suite/`, 26 apps, no code from the Open POSIX Test Suite, which is GPL-2.0-only) for the inventory's PSE52 + sockets + spawn interfaces; every kernel and libdune row is named by a case and every libc header by one, the same sources run on the host as an oracle (`make -C tests/host test`), `tests/board/posix-suite.yaml` runs them on a board, and `dbt posix --record` feeds the per-board outcomes into the POSIX-01 table (a failing case turns `provided` into `partial`, a result never upgrades). Board runs on the CardPuter and the T-Embed open (§6 "Pending board runs"); `[x]` when `tools/dbt/posix_results.json` holds both.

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
[ADR 040](docs/adr/040-config-layering.md) records the rule:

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
  translated by the generator, which is the shape [ADR 015](docs/adr/015-declarative-driven-architecture.md)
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
([`specs/SPEC-release-01-version-and-dbt-release.md`](specs/SPEC-release-01-version-and-dbt-release.md)).
**Delivered by RELEASE-02** ([spec](specs/SPEC-release-02-online-flash.md)): the tag-triggered workflow, the GitHub Release and the web flasher page. First tag `v0.5.0` pushed 2026-12-14 (pre-release). The next tag follows the ABI at tag time (`main` is ABI 7, `0.7.0`, on 2026-12-16).

**Open questions, deliberately unanswered here:**

- Are both wanted, or does B make A a distraction?
- If A: build variant (`board.yaml` → `boot: sd_only`?) or runtime fallback on a missing `sysbin`?
- Does relaxing the flash-first invariant need an ADR before any code?
- Ordering: Phase 26 does not touch `vfs.c`'s mount logic, but **Phase 27 rewrites the VFS
  wholesale**. Doing Route A before 27 may mean writing the SD-only path twice.

---

## 6bis. The pocket multitool — Flipper-class firmware on the T-Embed 🟣 MILESTONE

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

## 6ter. The app collection — DuneOS as a multi-board multi-tool (APPS-01)

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

### Infrastructure, in dependency order

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

### App families

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

### First app

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

### WIFISCAN-01

Moved to [project/roadmap/apps.md](project/roadmap/apps.md).

### Phase 26 — OSAL and scheduler portability

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 27 — VFS rework and network stabilisation

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Milestone — Finished Xtensa product 🟣 GATES PHASE 28 AND THE PUBLIC RELEASE

**Owner decision, 2026-12-12/13.** No non-Xtensa port (Phase 28 onward), no first public release
and no launch posts (Reddit, Discord, later Hacker News) until this milestone is closed. Reason:
know what the HAL really is, and what a port must rewrite, before attacking another architecture.
**Owner decision, 2026-12-17: the milestone also holds everything that fixes an abstraction the
port would otherwise rewrite.** A port is only worth doing on finished abstractions; otherwise
every remaining decoupling is done twice, once for Xtensa and once for the new architecture. So
before any new architecture the milestone includes the POSIX section (POSIX-02..07), the end of
Phase 26 (OSAL-03 PicoLibc, OSAL-04 WiFi blob, code landed), Phase 27 completely (N3, N4, the native
`duneos_vfs` replacing `esp_vfs`, and the lwIP vendoring decision, taken before the port: done 2026-12-17), and
Phase 28.5 (ESP-IDF decoupling of the entry point: it fixes the core/SDK boundary the port must
respect).

1. **Finish Phases 20, 26 and 27.**
   - [x] TLSF-02 — a pool for captured runs (`specs/SPEC-tlsf-02-captured-pool.md`): board run 2026-12-14.
   - [ ] TLSF-01 board runs AC12 (Phase 20): launcher handoff path and the CardPuter radar re-run still open (AC11 CardPuter and AC12 from-shell runs on both boards done 2026-12-17).
   - [x] OSAL-02 — `freertos/*.h` and `esp_heap_caps.h` out of the last core files
     (`specs/SPEC-osal-02-core-purge.md`): board run 1, 2026-12-14.
   - [x] OSAL-03 (PicoLibc vendored for apps, [ADR 063](docs/adr/063-app-libc-vendored-picolibc.md)):
     board run passed on both boards 2026-12-18 (`test_posix_libc` 32 checks, 0 failed).
   - [x] OSAL-04 (WiFi driver reaches the blob only through the WiFi HAL, #219): board run passed on both boards 2026-12-17.
   - [x] N4 (`poll()` + `vfs.h` → `int`/-errno, ABI 8; #204): board run passed 2026-12-17 on both boards (poll windows, five kills while blocked in `poll()` stop at a safe point in 1-3 ms, no alert).
   - [x] N3 (kernel owns the WiFi `struct netif`, #202): board run passed 2026-12-17 on both boards (association, DHCP, ping to the internet, reconnect after a drop, 0 alerts).
   - [~] The rest of Phase 27: the native `duneos_vfs` stages S0-S2 and S4 are merged; S3 (sockets) is delivered on host and build gates, its board run is pending (§6); S5 (purge) is delivered on host and build gates, board run pending (§6); `hal_net.h`, BSD sockets remain.
   - [x] **lwIP decision (owner, 2026-12-17)**: ESP-IDF's lwIP behind a narrow seam on ESP-IDF targets, upstream lwIP vendored at the first non-ESP-IDF target (ADR 013 addendum, `specs/SPEC-net-lwip-01-stack-decision.md` option A). [detail](project/roadmap-archive.md#r-035)
   - [~] **PWR-01 — screen off on inactivity**: backlight off + ST7789 `SLPIN`, wake on any input.
     DELIVERED (host/pytest gates); board run 2026-12-14: the idle knob works, darkness and wake need a human; board run open ([spec](specs/SPEC-pwr-01-screen-off-idle.md),
     [ADR 051](docs/adr/051-screen-idle-policy.md)); two-board run (CardPuter, T-Embed, 60 s) pending.
   - [ ] **PWR-02 — automatic light sleep** (`CONFIG_PM_ENABLE` + tickless idle). Blocked by the
     polled keyboard/encoder and by USB-Serial-JTAG/CDC dropping in light sleep: needs Phase 31's
     input ISR first.
   - [ ] **PWR-03 — "sleep" menu entry / button** ([spec](specs/SPEC-pwr-03-sleep-and-wake-locks.md), proposed) = deep sleep, wake on an RTC GPIO; wake is a
     reboot. The CardPuter's matrix keyboard cannot wake the chip, a dedicated button can.
   - [ ] **Wake locks** (`PM_LOCK_CPU`, `PM_LOCK_DISPLAY`), moved from Phase 31.
3. **Settings and look.**
   - [ ] SETTINGS-03..07 (§4sexies).
   - [~] **System-wide theme**: DELIVERED by SETTINGS-02 (code and host gates; board runs in §6).
     The choice is the persisted `theme` pref (ADR 054): `ui_create()` and `ui_icon_theme()`
     resolve it once per process, Settings saves it, the launcher, `iconcache` and `drview`
     follow. Palettes: the owner's landing-site palettes (5 palettes × dark/light) plus `dune`
     (brand navy/orange/sand), the default — owner decision 2026-12-15; the eleven palettes
     shipped with ICONS-02. Left: apps already running keep their theme until restarted (no
     live broadcast).
   - [~] SETTINGS-08 — wallpaper: DELIVERED (code and host gates; board runs in §6).
   - [~] **ICONS-04 — a distinct glyph for every app**
     ([spec](specs/SPEC-icons-04-app-glyphs.md)): ICONS-02 copied the category glyphs into each
     app's `icon.svg`; each app now has its own MDI glyph, and `test_app_icon_glyphs.py` refuses an
     app icon equal to a category or to another app. Code delivered; board run pending (§6).
   - [~] **ICONS-03 — prototype of the on-device SVG icon renderer, judged on host**
     ([spec](specs/SPEC-icons-03-svg-render-prototype.md)): nanosvg's rasterizer (11 KB measured on
     xtensa `-Os`; full nanosvg is 33 KB plus unexported libm and soft double, rejected) + a path-only
     parser, single precision. Host PNGs of style B (dark tile, category-colour border and Material
     glyph) at the carousel's exact sizes, 2 themes, both panels. Owner decision 2026-12-14.
   - [~] **ICONS-02 — SVG icons rendered once per size and theme, cached on the SD**
     ([spec](specs/SPEC-icons-02-svg-icon-cache.md)): `icon_svg` in the manifest (path subset,
     ≤ 2 KB, ≤ 8 shapes, theme-role fills); dbt prerenders `/sd/share/icons/<theme>/<size>/`; a
     one-shot `iconcache` bin renders what is missing on the device; the carousel blits 1:1, the
     launcher never contains the renderer; generic `application` icon as the only fallback.
     Owner validated style and sizes 2026-12-15; eleven themes, `dune` by default. Code
     delivered (renderer `tools/iconproto` shared with dbt's `iconrender` and the `iconcache`
     bin, ABI unchanged); **board visual check on M and T pending (§6)**. Follow-up
     (RELEASE-04): the SD tree built by `dbt release` and `dbt system deploy` holds the
     icon cache of the `apps_flash` and `apps_sd` apps; the `data:` trees (e.g.
     `i2cscope/*.scn`) are not in the release zip yet.
   - [~] **LAUNCHER-03 — the launcher is a neutral core and swappable fronts** ([spec](specs/SPEC-launcher-03-core-and-fronts.md), [ADR 068](docs/adr/068-launcher-core-and-fronts.md)). `apps/user/launcher_core/` (catalogue, selection, verdict, launch, iconcache trigger, by app index) is compiled into the carousel front `launcher`, as `shell_core` is into the shells; the grid front is a separate spec. The launcher takes no more RAM than before on either board. **Board run pending (§6).**
   - [x] **LAUNCHER-SPEED-01** ([spec](specs/SPEC-launcher-speed-01.md)): glyph runs in `gfx_text` and a field-only status bar repaint; delivered, both boards run.
   - [x] **SD-FAST-01**: the kernel skips the status command ESP-IDF sends after a good SD read (0.5 ms of about 2.5 ms per single-sector read); delivered, both boards run.
   - [x] **SMALL-FIXES-01** ([spec](specs/SPEC-small-fixes-01.md)): `true`/`false` builtins, a `PSRAM` row in `free` (`duneos_meminfo_t` +3 fields, ABI 11), `iconcache` heap for 128 px on PSRAM boards, `DUNEOS_SD_FREQ_KHZ` applied (20 MHz kept everywhere); run 2026-12-19 on CardPuter, T-Embed and Guition (3 boots each, no panic or watchdog; Guition `iconcache` rendered 15 icons at 128 px, pool 131072 B in PSRAM, no ENOMEM). Open: a faster SD clock, if any board ever declares one.
   - [x] **ICONS-PACK-01** ([spec](specs/SPEC-icons-pack-01.md)): one `icons.pack` per theme written by dbt and read first by the launcher, with an offset cache; on the CardPuter a move takes 255 to 159 ms (categories) and 194 to 122 ms (apps); delivered.
   - [x] **SDK-SLIM-01 — smaller SDK code in every app** ([spec](specs/SPEC-sdk-slim-01.md), ADR 022 addendum). [detail](project/roadmap-archive.md#r-036)
   - [~] **SDK-SLIM-02 — font stored once, palettes out of the apps** ([spec](specs/SPEC-sdk-slim-02.md), ADR 022 and 054 addenda). `cardputer-full` exec + data 481296 -> 470396 B, `t-embed-full` 540996 -> 529324 B; F-B measured -8 B and rejected. **Board run pending (§6).**
   - [x] **RAM-GC-01 — every Xtensa `.dap` is garbage-collected from `app_main`** ([spec](specs/SPEC-ram-gc-01-dap-section-gc.md), ADR 022 addendum). Per-function sections, `ld -r --gc-sections` and a merge script (`tools/dbt/toolchain/app_gc_xtensa.ld`): the CardPuter boot set 77088 -> 65704 B resident (-14.8%), the launcher 34128 -> 27524 B, the T-Embed boot set 78784 -> 66048 B; the CardPuter S2a background no longer short (exec pool 69976 -> 58624 B). RISC-V keeps its link; LTO rejected. Loader and ABI unchanged. **Board run pending (§6).**
   - [~] **MEM-01 — the launcher starts, and iconcache renders, on both boards**
     ([spec](specs/SPEC-mem-01-launch-memory.md), ADR 008 and 023 addenda). D1-D7 delivered. **Board checks B0-B9 pending (§6).** HEAP-PSRAM-01: heap pools >8 KiB use PSRAM (T-Embed run passed 2026-12-18). **RAM-02**: heap code in flash (passed). **RAM-03** ([spec](specs/SPEC-ram-03-internal-ram-levers.md)): klog ring in RTC SLOW (7680 B), `main_task` freed, supervisor stack measured, MTP payload per SendObject, wifi_daemon survey on demand. Board run 2026-12-16 (CardPuter `cardputer-full`): idle free 119080 B (RAM-02 alone 90880), WiFi up free 60684 B, 2-min stress low-water 45224 B (target > 30000 met, AC-B1); supervisor stack default 24576 -> 7168 B (peak 3676 B); `ram_budget.yaml` re-measured. Left: re-run after the resize (AC-B7), cold-boot half of AC-B2, forced-exhaustion half of AC-B3, launcher to settings keyboard path.
4. **Close the open board validations.**
   - [ ] 24.7 — recovery pin (SAFE-01 criterion 13; AC16 passed 2026-12-14, AC13 needs a human holding the side key).
   - [ ] 24.14 — input intents, criteria 18/19 of `specs/SPEC-input-portability.md`.
   - [x] 24.9.5 — `run test_crash` returns to the prompt without restarting the shell (2026-12-14).
   - [ ] AUDIO-01 — board runs AC17-AC20 (`specs/SPEC-audio-01-i2s-audio.md`); AC19 partial 2026-12-14, the audible tone needs a human.
   - [~] **BRICK-01 — no board ends up unrecoverable without opening it**
     ([spec](specs/SPEC-brick-01-no-unrecoverable-board.md)): task-watchdog panic, explicit
     interrupt watchdog and print-and-reboot (project-wide), the reset reason logged at boot, and a
     `dbt system check/build/flash` rule that a TinyUSB profile keeps `reboot download` reachable.
     Kernel liveness sections (`liveness.c`, `liveness_guard.c`) reboot the board when one elementary
     hardware operation makes no progress for its own budget (one SD command through the host's
     `do_transaction`, which also covers FatFS, app I/O and the USB MSC sectors; one CDC TX flush;
     5 s each): a task **blocked** forever is invisible to the idle-only task watchdog.
     `CONFIG_DUNEOS_LIVENESS_TEST_HOOK` (default n) ships the board-run blocking hook.
     DELIVERED (host gates), board run open (§6).
   - [~] **RESET-01 — recover a hung TinyUSB board from the PC**
     ([spec](specs/SPEC-reset-01-usb-touch-recovery.md)): a DTR drop at exactly 1200 baud on the CDC
     port reboots into ROM download mode, at 2400 baud into a plain reboot, decided by the pure
     `usb_touch.c` in the TinyUSB task (no lock, ROM software reset), so a blocked `usb_shell` no
     longer needs a battery pull. `dbt reboot [--download]`, and `dbt flash kernel` / `system flash`
     on a running CDC board: shell command first, the touch after 3 s. `apps/user/test_block`
     blocks the shell. ABI unchanged. DELIVERED (host gates), board run open (§6).
   - [~] **SD-BUSY-01 — the PC and the board share the SD card through MTP**
     ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)): MSC hands the PC raw sectors, so
     the board must stop using `/sd` meanwhile (seen 2026-12-14: `sdmmc_read_blocks failed (0x103)`
     every ~2.5 s). Owner decision 2026-12-14: the board must keep using its SD; MTP makes the
     board the only FAT owner, the PC goes through it ([ADR 052](docs/adr/052-usb-file-transfer-is-mtp-not-msc.md)).
     `usb.mtp` is the default on both boards; `usb.msc` stays an explicit, exclusive option.
     The responder (`mtp.c`: handle table, datasets, VFS mapping) is host-tested
     (`tests/host/test_mtp.c`); the TinyUSB transport (`drv_usb_mtp.c`, a class driver) compiles and
     links for the T-Embed but has **never run on a board**, and the CardPuter is not yet built:
     [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Limits and untested areas" lists what the first board run
     has to confirm (RAM cost included). Board run open (§6).
   - [~] **GFX-AUTO-01 — libgfx chooses its drawing model from the board, banded draw**
     ([spec](specs/SPEC-gfx-auto-01-banded-draw.md), [ADR 058](docs/adr/058-gfx-drawing-models.md)):
     `GFX_MODE_AUTO` (kernel framebuffer on fb0, else BANDED), `GFX_MODE_BANDED`, `gfx_frame`,
     `gfx_frame_region`, `gfx_set_band_height`, `gfx_effective_mode`; settings, radar and snake
     migrated, launcher and the rest stay STREAM. Host test `test_gfx_band`. Run 2026-12-16 passed (spec "Board run results"); owner visual check passed 2026-12-16 (settings and snake, both boards); open: radar on the T-Embed, at the next board run (§6).
   - [~] **MTP-02 — stable MTP object handles, faster SendObject, MTP device identity**
     ([spec](specs/SPEC-mtp-02-stable-handles.md)): the SD-BUSY-01 board run (2026-12-15) found a
     handle answering 0x2009 once the 64-slot table evicted it (libmtp `mtp-getfile` after a full
     enumeration, gvfs EIO), SendObject at 61 KB/s, and a device libmtp took for plain PTP. The
     handle table is now an index (`mtp_index.c`) over `/data/.mtp/index`, written once per
     record, with no eviction and no handle ever reused in a boot; SendObject payload is
     coalesced into 8 KiB aligned writes (`CONFIG_DUNEOS_MTP_WRITE_BUF`, one SD command each,
     inside the existing `sd/xfer` section); DeviceInfo carries VendorExtensionID 6 and the USB
     strings. Host tests in `tests/host/test_mtp.c`; board run open (§6).
   - [~] **DEPLOY-01 — `dbt` writes the SD card over MTP, MSC or a mounted directory**
     ([spec](specs/SPEC-deploy-01-mtp-msc.md)): `dbt system deploy <gvfs path>` stopped at the first
     file (gvfs-mtp takes only whole-file pushes). `tools/dbt/sdtarget.py` is one SD-root interface
     (a directory, or the board through libmtp loaded by ctypes in `tools/dbt/mtp_libmtp.py`);
     `deploy`, `flash sd`, `buildall` and `system deploy` take `--to`, `--mtp [bus:devnum|serial]` and
     `--force`, and with no target auto-detect (board, MSC drive, a volume holding
     `.dbt-deploy.json`, `.duneos_sd`). A file is replaced by delete then send and skipped when the
     manifest on the card matches; counts are printed and a failure exits non-zero. Host tests use
     a fake backend. Board run open (§6). Follow-up: a WPD backend so `--mtp` works on Windows.
   - [~] **USB-04 — the T-Embed shows its SD card as a USB drive, safely**
     ([spec](specs/SPEC-usb-04-tembed-usb-drive-safe.md)): USB-03 was reverted after a freeze in a
     bulk MSC write. The MSC sector callbacks are now DuneOS's own (`drv_usb_msc_io.c`, linked over
     esp_tinyusb's with `--wrap`): one sector transfer takes the SD command-stream lock with a 1 s
     bound and answers the host with a CHECK CONDITION (NOT READY on a timeout, MEDIUM ERROR on an SD
     error) instead of silence, and a failed write reaches the host on that command; device-side SD
     commands fail (as `EIO`) from the host's first sector transfer until the bus is
     unconfigured (an eject is not seen); the SD command timeout is 2 s so sdspi's busy spin
     cannot trip the task watchdog. **Open item (Q3):** the `-EBUSY` the spec asks of app-facing
     `/sd` calls is not delivered: it needs `api.c`/`symbols.c` to call `duneos_vfs_path_busy()`,
     outside this spec's file scope. The investigation is in
     [`docs/dev/usb-msc-shared-spi.md`](docs/dev/usb-msc-shared-spi.md). OTG is the T-Embed default
     (owner decision 2026-12-14): `usb_shell` on the CDC port in every `t-embed-*` profile, no JTAG
     auto-reset (`reboot download`, or the knob at reset). DELIVERED (host/build gates), board run
     open (§6).
5. **Phase 24.12 moves here** — app-facing contracts must break before a public `.dap` catalogue
   exists, not after.
   - [~] **SPI → spidev**: `struct spi_ioc_transfer`, `SPI_IOC_MESSAGE(n)`, one node per bus+CS
     instead of `SPI_SET_CS`; `libst7789` and `libcc1101` migrated. Host and build gates done; board
     run open (§6).
   - [~] **UART → termios**: `TCGETS`/`TCSETS` on the UART nodes and `<termios.h>` through libdune;
     the board's `default_baud` is the boot value. Host and build gates done; board run open (§6).
   - [x] **evdev / fbdev review** against the Linux models: recorded in ADR 019, nothing changed.
6. **Flash minimal, assets on SD.**
   - [~] `.dr` images (splash logo, launcher icons, wallpapers) and non-essential apps move to SD.
     Flash keeps only boot-critical apps: the board's shell, splash, launcher, the input / battery /
     log / wifi daemons, settings, and small `bin/` commands (`reboot`, `usbmode` included).
     ASSETS-01 ([`specs/SPEC-assets-01-flash-minimal-sd-assets.md`](specs/SPEC-assets-01-flash-minimal-sd-assets.md)):
     DELIVERED (host/build gates), **board run open** (both boards, with and without SD). Owner answers: flash
     also keeps `application.dr` at each carousel size (ICONS-02; the category icons moved to the SD cache), the `wifi` app, and `bqinfo`/`bqprov` on the
     BQ27220 boards; wallpapers live under `/sd/share/wallpapers/` (SETTINGS-08: `dbt` converts `assets/wallpapers/*.png` to panel-sized `.dr` onto the SD tree, never into flash).
   - [x] Flash stays self-sufficient without SD: the launcher lists `/bin`, `/sd/bin` and `/sd/apps`
     together (flash copy wins a name clash), looks every icon up SD-first with a flash / initials
     fallback, and the splash logo is `/sd/etc/splash/logo.dr` with the procedural mark (SPLASH-01)
     as the fallback.
   - [~] `t-embed-gfx` fits its 1 MiB sysbin again (it did not: LittleFS metadata,
     pre-existing). Fixed by ASSETS-01 (assets moved to SD, not a larger `_SYSBIN_SIZE`); CI's
     `dbt system size` step gates every profile. The flash run is in the pending-board-runs list.
7. **T-Embed SD reliability.**
   - [~] Boot logs `sdmmc_send_cmd returned 0x108` with a good card (fix delivered, see SD-01 below). Not the power rail
     (the boot core raises `BOARD_POWERON`, GPIO15, 50 ms before the VFS). Suspect:
     `duneos_vfs_mount_sd()` (`kernel/duneos_kernel/src/vfs.c`) initialises the shared SPI2 bus and
     mounts without first driving the sibling chip-selects high (display CS 41, CC1101 CS 12). Fix:
     bspgen emits the other CS pins of a shared bus, the mount drives them high first. Kernel +
     board change → LEG-37 two-board run.
   - [~] SD-01 ([`specs/SPEC-sd-01-shared-spi-cs.md`](specs/SPEC-sd-01-shared-spi-cs.md)): DELIVERED
     (host/build gates, `DUNEOS_SD_SIBLING_CS_PINS` + deselect before `spi_bus_initialize`); board run
     open — board run 2026-12-14: three warm boots OK on both boards; still open, human only: power-off boots and the `subghz_replay` CC1101 probe.
8. **Release flow.**
   - [~] LEG-23 first: the version source (`DUNEOS_VERSION_STRING`, no separate `VERSION` file) and `CHANGELOG.md` are delivered by RELEASE-01; tag `v0.5.0` pushed 2026-12-14 (pre-release).
   - [~] `dbt release`: one merged flashable `.bin` per board (esptool `merge_bin`, offset 0) and an
     ESP Web Tools `manifest.json` — DELIVERED by RELEASE-01 ([spec](specs/SPEC-release-01-version-and-dbt-release.md)); board run 2026-12-14: the merged `.bin` boots on both boards; open, human only: the launcher catalogue check.
   - [~] A web-flash page on the existing GitHub Pages site (Chromium-only, Web Serial) — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)): full install and update, online but not announced; board run open.
   - [~] **RELEASE-04 — the release ships the SD tree, image conversion happens on the PC**
     ([spec](specs/SPEC-release-04-sd-tree-in-zip.md)): one staged SD tree (apps, `etc/splash/logo.dr`,
     icons) zipped as `-sd.zip` and copied by `system deploy`; the web-flash user got the procedural
     splash because the logo was not in the zip; a card dropped mid-deploy crashed `_convert_etc_pngs`.
     DELIVERED by RELEASE-04; board run open.
   - [~] A downloadable `.dap` catalogue for SD — written by `dbt release` (RELEASE-01), published as `sd.zip` per board (RELEASE-02 [spec](specs/SPEC-release-02-online-flash.md); RELEASE-04 [spec](specs/SPEC-release-04-sd-tree-in-zip.md) added the icons and the splash logo to it); board run open.
   - [~] RELEASE-03 ([spec](specs/SPEC-release-03-flash-page-selector.md)): the web-flash page becomes one form (board / version / mode) over a generated `flash/index.json`, every release laid out under `flash/<version>/<board>/`; board run open. Pages grows by about one board-set per release; a cap or pruning rule is left for when it nears the Pages limit.
   - [~] A tag-triggered GitHub Actions release workflow — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)); ran for `v0.5.0` on 2026-12-14 (release assets for both boards); board run open.
   - [~] `docs/user/flashing.md` points at the web flasher instead of saying it is planned — DELIVERED by RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)).
9. **Exit criterion — the port inventory.**
   - [x] Every remaining ESP-IDF / Xtensa touchpoint in the kernel, the SDK and dbt: where it is,
     behind which interface, and what the P4 port must rewrite. Phase 28 opens when this list is
     complete; the list becomes Phase 28's plan. DELIVERED by PORT-INV-01
     ([spec](specs/SPEC-port-inv-01-port-inventory.md)): [`project/port-inventory.md`](project/port-inventory.md),
     gated by `dbt port-inventory --check`.

### Pending board runs — one grouped hardware session

Owner policy, 2026-12-13: specs merge on green CI and their hardware runs are done together. The
2026-12-14 session (main `fc8c2e7`, CardPuter and T-Embed, headless over serial) closed what it could;
what remains is mostly human-only. A run is recorded in the spec's own row, which then becomes `[x]`.
M = M5Stack CardPuter, T = LilyGo T-Embed CC1101. Each row is a LEG-37 run: no stack-overflow or
end-of-stack watchpoint report, no watchdog reboot.
A row whose run fully passed moves to [project/roadmap/board-runs-passed.md](project/roadmap/board-runs-passed.md); this table lists what is still open.

| Spec | Board | What is still open |
| --- | --- | --- |
| NET-RAM-03 AC15-AC23 ([spec](specs/SPEC-net-ram-03-m5-ram-and-teardown-gaps.md)) | M + Core + T | Scripts `net_ram_idle`, `net_ram_m5`, `net_ram_m5_transfer`, `net_ram_ap_m5`, `net_ram_ap_get`, `net_ram_ap_beside_sta`, `net_ram_down` in `tests/board/`; probe build for the region dump; figures go into `idle_itemized`, `reclaim` and `network.floor` of `boards/m5stack-core/ram_budget.yaml`, each pending row naming its run. |
| NET-RAM-01 AC17-AC21 ([spec](specs/SPEC-net-ram-01-network-ram-ledger.md)) | M + T + Guition | Scripts in `tests/board/net_ram_*.yaml`; record per [procedure](project/net-ram-ledger.md). |
| NET-RAM-02 AC15-AC21 ([spec](specs/SPEC-net-ram-02-wifi-teardown-and-measurement-gaps.md)) | M + Core (+ T) (+ Guition) | **Run 2026-12-20, main 5937e080, headless; T-Embed as the open peer AP. Passed:** AC20 LEG-37 on M, Core and T, 3 reset boots each (no power cut), shell reached, `free`/`ps`/`ifconfig`/`iw scan` run, klog clean, boot-stack peaks M 4516/4468/4532, Core 4264/4296/4312, T 4520/4552/4600 of 5632; AC15 points 6 and 8 on M (`driver deinit` row +28084 B; post-stop free 111364, 111244, 111148, 111048 over the cycles, about 100 B lost per cycle); AC17 residue on the Core (daemon alone 12612 B, its `/tmp` files 8208 B, 648 B below a fresh boot after the removal, three cycles identical) and on M (identical cycles); the stock ESP-IDF reference on the Core (`project/net-ram-ledger.md`, "DuneOS against stock ESP-IDF"). Measured into `boards/m5stack-cardputer/ram_budget.yaml`: sta 41304, ap 54324, apsta 54400, lwIP thread 4016, NVS and event loop 5292 (the first driver init of a boot costs 31936 B, later ones 26644 B). **Failed or open:** AC15 point 5 on M: a full stop leaves 12672 B below a fresh boot (132244 -> 119572), 3364 B above the measured permanent 9308 B, not attributed. AC16 on M: right after `ifconfig wlan0 down`, `iw status` reads `connecting`, and `down` only at the 60 s check (the published state lags the down); `up` plus `iw join --temp` associates again. Core: the driver never starts with `wifi_daemon` resident on `m5stack-core-netram` (klog `wifi init deferred: internal RAM tight`, 36028-52148 B free), so AC15/AC16/AC17 bring-up points, AC18 and AC19 have no Core figure, and `ap_smoke` exits with code 1. `ap_smoke` started while the station is associated exits with code 1 on M too (the baseline repeat cycles). AC18/AC19 TCP points: `test_netmem` waits for a default route, which the peer's soft-AP does not give, so they need the saved network (`10.30`); the CardPuter rerun over it was cut by the board staying in its ROM loader after `esptool --after hard-reset` (USB protocol errors, a reset by hand is needed). The probe build's `/tmp/state/lwipstats` read back empty on M (cat printed nothing), to check. A station of the board's own AP cannot fetch `GET /`: no HTTP client ships, and `test_netmem conns` also waits for a default route. Guition not on the bench (its build changed: AC20 open there). The CardPuter stock reference is open. |
| WIFI-AP-01 ([spec](specs/SPEC-wifi-ap-01-soft-ap.md), ADR 013) | M + T | LEG-37 run on both boards (no stack-overflow or watchpoint report, no watchdog reboot); a phone joins `ap_smoke` and loads `/`; the passphrase appears in no log or klog; the measured free-RAM floor replaces the 16 KiB pre-flight placeholder; the M5Stack Core variant if it is on the bench. |
| NET-FIX-01 ([spec](specs/SPEC-net-fix-01-netdev-followups-and-ping.md)) | T + Core | LEG-37 (3 boots each), `tests/board/net-fix-01.yaml`, AP loop of 20, ICMP ping diagnosis with bisection on the T-Embed, RAM record on the Core (idle drop at most 256 B). |
| NFC-02 AC21-AC25 ([spec](specs/SPEC-nfc-02-flipper-level-nfc.md)) | T | Owner steps, own cards, `run nfc` from a shell with `dbt deploy` of the app. **AC21:** read a personal NTAG21x: type, UID and `Pages read = Pages total` shown; Save creates `/sd/nfc/<name>.nfc`; on a PC the file starts `Filetype: Flipper NFC device` / `Version: 4`, and a Flipper (if any) opens it; `battery_daemon` keeps reporting during the read. **AC22:** read a personal Classic 1K with the default keys, record the time; put a non-default key of the card in `/sd/nfc/assets/mf_classic_dict_user.nfc`, read again, the sector opens; Back during the dictionary run returns to the menu within 1 s; a second Read works with no reboot. **AC23:** Saved lists the files, the info screen shows them, Rename with the rotary on-screen keyboard works, Delete asks first; an NTAG holding a URL shows it in the NDEF view; a Wi-Fi NDEF tag shows SSID and key on screen and `klog` contains neither. LEG-37: a new 16 KiB app, record the stack high-water mark and `free`, look for `alloc failed`. The first real contact with the PN532 (NFC-01 AC13/AC14 were never run): a wake or reset problem in `libpn532` may surface here. **AC24:** clone a personal Classic 1K dump onto a Gen1a card, then onto a Gen2 card if the owner has one; reading the target gives the source dump (confirmation screen shows both UIDs first; a plain card must end with "the card refused a write", not a brick). **AC25:** Emulate NDEF of a saved NTAG holding a URL; a phone held on the T-Embed opens the same URL, Back stops it. **Headless first:** `run nfc probe` from a shell prints the PN532 firmware line (or `PN532 no answer (-errno)`) and, with a card on the reader, its type and UID length; the apps otherwise only draw on screen. **Headless run passed 2026-12-19** (T-Embed, #253): `run nfc probe` answered `PN532 IC 0x32 firmware 1.6 support 0x07` (exit 0), `nfc` loads with 28892 B exec and its heap in PSRAM. AC21-AC25 still pending. |
| Phase 28.5 ([spec](specs/SPEC-28-5-esp-idf-decoupling.md), ADR 065) | M + T | **Partial 2026-12-18** (main `140cd52e`, headless; boots by flash and `reboot`): release profile of each board, three boots each reach the launcher; boot-stack peaks M 4532/4436/4452, T 4520/4520/4520 of 5632 (least free 1100 B; `WORST_PEAK` M raised to 4532); banner `DuneOS 0.10.0 (ABI v10)`; T `ls /sd` lists the card; no `previous reset` line, 0 alerts. Open: three cold boots by power cut (owner). |
| EDIT-01 ([spec](specs/SPEC-edit-01.md)) | M + T | **AC19-AC21 passed 2026-12-18** (headless, `*-full`, branch at `9cb5cef0`): `edit` usage + `2`; `e13k.txt` (12289 B) too large, `ebin.bin` binary, `/sd` directory, each `1`; `run -b edit /sd/e12k.txt`, `ps` lists `edit` (M heap 16548/20480, stack 4288/6336; T 16512/20480, 3488/6336); `free` M 137348 -> 108524 B (largest 94208 -> 67584, exec pool 42992 -> 57284 / 65536, arena free 4384 -> 1564), T 231575 -> 223231 (data and heap in PSRAM); 0 `alloc failed`; `kill edit` ends it; `wc -c` 12288, no `.tmp`. 3 boots each, peaks M 4452/4484/4516, T 4520/4600/4536 of 5632 (`WORST_PEAK` T raised to 4600), 0 alerts, `test_crash` returns. **Open, human:** AC22-AC25 human: files -> a `.txt` -> Enter opens edit; type, Enter, Backspace across a line join, arrows; Esc on a dirty buffer opens the menu and Save and quit returns to files in that folder with the file selected; Esc at files' root returns to the launcher; `edit /sd/new.txt` creates a file, "Quit without saving" leaves it unchanged, typing past the 4 KiB room shows `Buffer full`; T: the knob moves one line per detent, a press edits the line through the on-screen keyboard, a hold opens the menu (Insert line below, Delete line, Save), the back key on a dirty buffer opens the quit menu; both: a saved file survives a power cycle, a `.tmp` left by an unplug during a save holds the complete new text. LEG-37: the app is new, 20 KiB pool, 6336 B stack: no watchdog or watchpoint report. |
| SCRIPT-01 ([spec](specs/SPEC-script-01.md), ADR 037) | M + T | AC22 of the spec, `cardputer-full` over CDC `usb_shell` and `t-embed-release`: `script01.sh a 'b c'` from `/sd/bin` prints only `PASS`, `$?` 0; a multi-line block typed at the prompt shows `> `, Ctrl-C at it drops it; the deepest path runs and one level more prints `shell: nested too deep`; after it `ps` `stack_used` is under `stack_size` minus 512, `free` within 1 KiB, no watchpoint report in `klog`; M: a multi-line `for` in `g_shell`; `selftest.sh` passes. **M passed 2026-12-18 (headless re-run, `cardputer-full`, fix `10c576b0`: the `$(...)` capture is read through a stack chunk):** 3 boots (boot stack peak 4388/4404/4356 of 5632, 0 alerts), `echo A$(echo hi)B` prints `AhiB`, `x=$(echo one two); echo "[$x]"` prints `[one two]`; (1) `script01.sh a 'b c'` prints 14 `PASS`, 0 `FAIL`, `ALL PASS`, `$?` 0; `selftest.sh` runs to `=== done ===` with `subst: hello world`; (5) `usb_shell` stack 7952/11264; (6) `free` 137352 -> 137352 B; (7) `klog` has no `EFAULT`/`outside app` line and no stack or watchpoint report; `test_crash` returns to the prompt. The earlier run on the same day had failed on both boards: `$(...)` returned an empty string because the heap capture buffer was refused with EFAULT (`usb_shell` has no heap pool); that run passed (2) a `for` block typed line by line shows `> ` and prints `L1 L2`, (3) Ctrl-C at `> ` drops the block, (4) depth 3 stops with `shell: nested too deep` without a crash, which this re-run did not repeat. **Open:** T (`t-embed-release`) re-run of the fix, and (8) the multi-line `for` in `g_shell` (M). |
| IR-03 ([spec](specs/SPEC-ir-03-flipper-parity.md)) | T | Owner's TV: Learn New Remote captures a power button (decoded or raw), naming it and the remote saves `/sd/infrared/<name>.ir`; Saved Remotes lists it, Send turns the TV off/on, rename and delete of a button and of the remote work, and a power cut mid-save leaves a whole file (AC27, AC31 partial). `ps` heap of `infrared` under its 16384 B, no watchpoint report, no watchdog reboot (LEG-37). **S3/S5 runs:** the CardPuter emits (a phone camera or the T-Embed in Learn sees GPIO44), `run infrared send` on the CardPuter and `run infrared learn 10` on the T-Embed agree on protocol, address and command (AC29), the CardPuter's read-access open fails with `ENODEV`, three cold boots per board with no canary, watchpoint, `alloc failed` or task-watchdog line (AC30, LEG-37), and 20 aborted universal sweeps with `free` within 1 KiB (AC31). **Headless run passed 2026-12-19** (T-Embed, #255): launch and `kill` of `infrared`, `ir_remote` and `ir_read` clean, no alert. AC27 still pending. **IR-03b (#256) run, both boards:** smoke 8/8, 3 reboots clean, boot-stack free 1132-1180 B on the CardPuter and 1080-1096 B on the T-Embed, INTERNAL free about 137.0 KB (CardPuter) and 245.6 KB (T-Embed); with the RMT TX encoder and ISR in flash the T-Embed `subghz txtest` is +0.10% and `noisetest` has 0 overflows; `run infrared learn 1` on the CardPuter prints `error: no receiver (19)`; CardPuter GPIO44 sent to the T-Embed in learn matched NEC 04/08, Samsung32 07/02, NECext 7C87/F40B and Kaseikyo 200280/3D0 (the GPIO44 emitter is confirmed). **Raw learn, cross-board 2026-12-19:** CardPuter to T-Embed raw records of 601 and 1001 durations were learned exactly (0% error, two tries each, no overflow, T-Embed `free` unchanged); a 201-duration record with two 40000 us spaces learned as `raw 101` because learn stopped at the first long gap, so RADIO-FOLLOWUP-01 implements SPEC-ir-03 Q6 (frames within 150 ms are one raw record, each gap kept as the app measured it, in both Learn and `infrared learn`); its board re-run is pending. **Still open:** the universal sweep and the BACK latency on screen, the AC14 corpus run, and `infrared` beside the resident set on the CardPuter (RADIO-FOLLOWUP-01: the launcher hands off to it, so the carousel path loads; from `run infrared` with the launcher resident it needs 24412 B of exec against a largest free extent of 15996 B, so it still says `Not enough space` until `kill launcher`). |
| LED-01 AC27-AC28 ([spec](specs/SPEC-led-01-addressable-leds.md), ADR 077) | M + T | **AC27, headless (LED-FIX-01 fixed the script's bare `ledbench` lookup and the `math` task-watchdog reset; its T-Embed run of `tests/board/ledstrip.yaml --usb 3-4` and the CardPuter run `--usb 3-2` are still pending, and with them the measured figures of the benchmark table of `docs/dev/sdk/led.md`, still "not yet measured"):** `dbt shell script tests/board/ledstrip.yaml --usb <port>` with the `*-full` SD apps: `ls /dev` lists `ledstrip0`; `ledbench frames 200` at least 500 fps, `capped 120` 60 +/- 3 fps; `cap` shows `est_ma` at most `max_ma`; `busy` EBUSY; `rmt` exits 0 with the strip open beside `/dev/lirc*` (T: the IR and sub-GHz emitters hold the other RMT blocks); `math` prints every line (fx at most 3900 ns/px, the figures go into the benchmark table of `docs/dev/sdk/led.md`); `free` before and after 20 `ledbench frames 10` within 256 B; no alert or `alloc failed`; `dbt system size` passes for `cardputer-full` and `t-embed-full`. LEG-37: a new driver, `.bss` and registration. **AC28, owner, no sound:** the test pattern shows the named colours in order (wire order, and on T the pin and the count of 8); `breathe` at brightness 10 flickers or steps nowhere; on T full white at full brightness stays visibly capped for 60 s with no reset and no USB drop; the strip is dark after BACK; fire, palette flow and rainbow cycle look smooth. A correction goes in `board.yaml` only. |
| PWR-01 ([spec](specs/SPEC-pwr-01-screen-off-idle.md), ADR 051) | M + T | The idle knob works. Still to see: dark 60-62 s after last input, idle launcher and a drawing app; any key/detent/button wakes it; the waking input is swallowed in the launcher; no garbage after wake. **Also re-check `drv_fb_st7789` on T** (launcher, waves and gfx_demo draw, screen-off/on keeps the content). |
| SAFE-01 criterion 13 / 24.7 | T | Hold the side key at boot: the recovery pin reaches the shell console (`usb_shell` on the T-Embed since USB-04; criterion 16 passed on `jtag_shell`, before it). |
| AUDIO-01 AC17-AC20 ([spec](specs/SPEC-audio-01-i2s-audio.md)) | M + T | AC19 partial. The audible `tone`; T display after cold and warm boot; second `/dev/dsp` open gets `EBUSY`. |
| SD-01 ([spec](specs/SPEC-sd-01-shared-spi-cs.md)) | M + T | Warm boots passed (3 each). Power-off boots; T `subghz_replay` CC1101 probe. |
| RELEASE-01 ([spec](specs/SPEC-release-01-version-and-dbt-release.md)) | M + T | The merged `.bin` boots. Catalogue `.dap` files copied to SD show up in the launcher. |
| RELEASE-02 ([spec](specs/SPEC-release-02-online-flash.md)) | M + T | `v0.5.0` is pushed (2026-12-14); the next run uses the current tag. From Chromium on the live page: full install erases without asking and boots to the launcher with `DuneOS 0.5.0 (ABI v5)` in klog (M enters download mode as the page says); `sd.zip` unzipped at the SD root shows its apps and the DuneOS splash logo in the launcher; an update with "Erase device" unticked keeps the saved WiFi network and a changed setting, with no `/data mount failed` in klog. |
| MAGIC-05 ([spec](specs/SPEC-magic-05-adc-calibrated-mv.md)) | M | `battery` read 4192 mV against 3864 mV earlier: compare with a multimeter, on battery and on USB (+-50 mV). |
| DBT-FLASH-01/02 | Windows | The `COMn` port check on a Windows host. |
| POSIX-04 ([spec](specs/SPEC-posix-04-env-and-signals.md), ADR 064) | M + T | `run test_posix_env` ends `0 failed` and a second shell sees no leak (AC12); `run -b test_posix_signals term` then `stop` logs `caught 15` and exits 143, `ign` and `none` are forced inside the grace period, Ctrl-C on `int` gives 130 (AC13); `run test_posix_signals kill` and `nosys` end `0 failed` (AC13). LEG-37: the stop path, spawn and the blocking wrappers changed. **Passed 2026-12-17** (after the args-redirect fix), both boards: test_posix_env 9/9; signals kill 9/9 ("caught 15"), nosys 7/7, abort 134, raise-dfl 158, Ctrl-C "caught 2"; `ign`/`none` forced at 1000 ms, `term` at a safe point. The rc after Ctrl-C was not read (the test harness). |
| POSIX-07 ([spec](specs/SPEC-posix-07-conformance-suite.md)) | M + T | Build and deploy the suite apps (`dbt buildall`, then `dbt deploy` from each `apps/user/posix_suite/<area>`), then `python3 tools/dbt.py shell script tests/board/posix-suite.yaml --usb <port> --log suite.log`; `python3 tools/dbt.py posix --record suite.log --board <board>`, `python3 tools/dbt.py posix`, commit `tools/dbt/posix_results.json` and the page. AC12: `free` after the suite within 1 KiB of before, `ls /tmp` and `ls /sd/posixts` hold nothing of the suite, `ps` shows only the resident services, klog has no alert. FAILs found become their own roadmap items. **Run 2026-12-19** (branch `factory/posix-07` d3de0903, headless, `*-full` sysbins from main `2742bbfd`, suite apps on the SD): both boards 82 pass, 9 fail, 0 unresolved, 4 unsupported (a crashed sequence was completed by re-running the remaining apps alone). FAILs, same on both: `time_gm` l30 (`now > 1000000000`), `fdio_fcntl` l46, `fdio_null_zero` l68, `thr_cancel` l334, `sync_rwlock_basic` l97, `sig_sets` l46, `sig_kill_probe` l81, `sig_kill_self` l94, `spawn_end_modes` l234 (`thr_stacksize` l76 also failed once on M). **The full script does not finish on either board**: after a failing `thr_cancel` the next launch hits a kernel exception (cause 28, load/store) and the board resets on the interrupt watchdog (T: loading `posixts_sync`, pc in the app exec pool, vaddr 0xa8; M: once loading `posixts_sync`, once in `posixts_spawn` with vaddr 0xa5a5a64d, a freed-memory pattern); the SD is not mounted after that reset until a second reboot. Each app run alone ends cleanly. **Fixed on the branch after the run** (re-run pending): the crash was an app ending with a thread still running (the leaked `thr_cancel` worker), which kept executing in the freed exec/data pools; the supervisor now deletes every thread of an exiting app before unload (`thread_reg.c`, host suite `test_thread_reg`, regression case `spawn_exit_with_live_thread`). `fdio_null_zero`, `fdio_fcntl` and `sync_rwlock_basic` were kernel defects, fixed (the recorded results of `posixts_fdio` and `posixts_sync` are dropped until the re-run). `time_gm`, `sig_sets`, `sig_kill_probe`, `sig_kill_self`, `thr_cancel`, `thr_stacksize` were case defects (kill reaches children only, cancel is ENOSYS, the clock is not set at boot, the macros of `<signal.h>` do no range check, a 32 KiB stack does not fit the CardPuter); the child kill is now `spawn_kill_child`. `abort` in a child ends as exit status 134, an honest `partial` row (`spawn_abort_status`). **Re-run 2026-12-19** (head 9e334486, kernel and `*-full` sysbin flashed from the branch, so a LEG-37 run; suite apps on the SD): **the full sequential script finished on both boards with no reset** (the `thr_cancel`/`posixts_sync` crash is fixed; `spawn_exit_with_live_thread` passes on both, klog shows `'posixts_spawn' exited with 1 thread(s) still running — stopped`). M: 92 pass, 1 fail, 0 unresolved, 5 unsupported; T: 90 pass, 3 fail, 0 unresolved, 5 unsupported. FAILs: `sig_kill_self` l110 (`rc == -1 && err == ESRCH`, both boards), `spawn_kill_child` l280 (`kill(pid, SIGTERM) == 0`, T only), `spawn_wait_options` l312 (`waitpid(-1) == -1 && errno == ECHILD`, T only). AC12 is not met: `ls /tmp` still holds `posixts_rb` after the suite on both boards (script step 30 fails), and `free` after the suite shows `services` +40 KB and largest internal block 94208 to 35840 B on M (29756 to 70576 B; T 36124 to 75588 B), a drop to be explained (the sockets app, or a leak) before AC12 closes; `ps` shows only resident services. Klog of the suite and of 3 reboots per board: no alert, no panic. Boot-stack peak M 4452 (suite boot), 4516/4532/4596 B on reboots; T 4536/4600/4600 B of 5632 B (margin >= 1032 B). Smoke script 8/8 on both boards. **Fixed on the branch after the re-run** (re-run pending): `sig_kill_self` used SIGUSR1, which `kill()` refuses with `EINVAL` (only 0, SIGINT, SIGTERM, SIGKILL are accepted); it now sends SIGTERM and expects `ESRCH`. `spawn_kill_child` failed on the T-Embed because `kill()` on a child whose task had not run yet returned `EAGAIN` (the child is registered before its task starts): the request now stays pending on the slot and ends the child at its first safe point (same for the shell's Ctrl-C path, `duneos_child_stop`); `spawn_wait_options` likely followed from it (a child left behind). `/tmp` `rename()` onto an existing name left two files of that name, so `unlink` of the target left `posixts_rb` behind: it now replaces the target. The 40 KB `free` drop is the TCP/IP stack and radio driver started by `posixts_sockets` through `duneos_wifi_init()` (no teardown exists; AC12 says so), not a leak. **Re-run 3 2026-12-19** (head f9a59510 = fe1b69a8 merged with main, kernel and `*-full` sysbin flashed from the branch, so a LEG-37 run; suite apps on the SD): **the full script finished on both boards with no reset, and `ls /tmp` holds nothing of the suite** (only system state files; `ls /sd/posixts` empty, `ps` resident services only). M: 93 pass, 0 fail, 0 unresolved, 5 unsupported; T: 93 pass, 0 fail, 0 unresolved, 5 unsupported (`thr_cancel`, `sig_mask`, `sig_wait`, `sig_pause`, `sig_suspend`); `sig_kill_self`, `spawn_kill_child` and `spawn_wait_options` now pass on both. `free` before/after the suite: M used 215828 to 254108 B (+38280), T used 123548 to 161904 B (+38356), the net stack staying resident as expected. Smoke script 8/8 on both boards; klog of 3 reboots per board has no panic, end of stack, alloc failed, watchdog, canary, EFAULT or nested hit. Boot-stack peak of 5632 B: M 4452 (suite boot), 4532/4468/4596 on reboots; T 4552 (before suite), 4552/4600/4536 on reboots (margin >= 1032 B).  |
| TLSF-01 AC11/AC12 ([spec](specs/SPEC-tlsf-01-pool-ownership.md)) | M (AC11); M + T (AC12) | `test_pthread` spawned with `heap_size`: `heap_used` back to 0, `internal_free` within 64 B. Ten boots and handoffs of launcher/tetris/wifi/radar with no corruption; stack high-water marks recorded. AC11 CardPuter run 2026-12-17: pool exit 0, free delta 0, `heap_used` not sampled. AC12 CardPuter 10 boots 2026-12-17 from the shell: 0 alerts (launcher 3792/5856, tetris 2944/5120, wifi 3600/6656 B); radar did not start (RADAR-CP-01, fixed, to re-run). AC12 T-Embed 10 boots 2026-12-17 from the shell (`t-embed-full`): 0 alerts (launcher 3040/5824, tetris 2560/5120, wifi 3024/6656, radar 2800/4992 B); only the launcher handoff path (needs key input) and the CardPuter radar re-run are still open. **2026-12-18** (main `140cd52e`, `cardputer-full`): CardPuter radar re-run passed, 10 boots, `run -b radar` from the shell each time: radar runs (DATA 3492, stack 2736-2816/5072, heap 3956/12288 B), boot-stack peaks 4372-4452 of 5632, 0 alerts, no `failed to start`/`alloc failed`. Open: the launcher handoff path (key input, owner). **New failure, T-Embed `t-embed-full`:** radar left running past 5 s (no LD2450 connected) resets the board on the task watchdog, twice (`previous reset: task watchdog — starved: IDLE0; CPU 0: 'radar' prio 2`); killed within 5 s it is fine. Not re-run. **2026-12-19** (main `2742bbfd`, `t-embed-full`): radar with no LD2450 ran 20 s under `run -b` (stack 2816/5024, heap 49300/57344), no watchdog reset, killed at a safe point; the earlier 5 s task-watchdog reset did not reproduce. Open: the launcher handoff path (owner). |
| 24.14 criteria 18/19 ([spec](specs/SPEC-input-portability.md)) | T, M | T: rotary direction and one notch per item. Both: the vkbd vs the line editor. |
| MEM-01 B0-B9 ([spec](specs/SPEC-mem-01-launch-memory.md), ADR 008/023 addenda) | M + T | B0: M, D1 commit only: record the `alloc failed` line the launcher hits (H1 says the relocation buffer). B1/B2: M, `cardputer-full` / `cardputer-release`, no keypress: launcher drawn, no `failed to start`, no `alloc failed`, `launch mem:` transient peak at most (largest before - 8192); record the line and the boot-to-launcher time against fd4713c. B3: both boards, `free` after boot: INTERNAL free/largest, arena, exec pool, kernel-ready figures, written into each `ram_budget.yaml` `null`; the gate's S1 prediction within 4 KiB. B4: M, delete one `<app>.dr` and `/tmp/.iconcache`, `restart launcher`: exactly one iconcache start (background, or the handoff line), >= 1 rendered, 0 failed, 0 unreadable, exit 0, icon back, no `EFAULT`. B5: M, five open/leave cycles: exec pool used identical after the 1st and 5th. B6: T, `t-embed-release` and `t-embed-gfx`: B1 and B4; `ps` shows both together unless S2a said `does not fit`. B7: both boards, `head -c 100 /bin/ls.dap > /sd/apps/bad.dap`, run `iconcache`: `unreadable 1`, non-zero exit; remove the file. B8: both, three cold boots reach the launcher, no watchdog or watchpoint report. B9: M, `stop launcher` then `run launcher`: starts, logs `launch mem:`. |
| ICONS-04 ([spec](specs/SPEC-icons-04-app-glyphs.md)) | M + T | After `dbt system deploy`, each launchable app shows its own glyph on M and T. |
| ICONS-02 ([spec](specs/SPEC-icons-02-svg-icon-cache.md), ADR 023 addendum) | M + T | After `dbt system deploy`: the launcher shows the style-B icons, 56/36/28 px on M and 64/40/32 px on T, drawn 1:1 with no scaling artefact, crisp on both panels. Delete one `/sd/share/icons/dune/<size>/<name>.dr`: the generic icon shows, `iconcache` runs in the background and the icon appears. Plugged to a PC (USB host owns the card): `iconcache` writes nothing. Check at least one dark and one light theme (`ui_icon_theme_set`). |
| SETTINGS-02 ([spec](specs/SPEC-settings-02-persisted-preferences-theme.md), ADR 054) | M + T | (a) Pick a non-default theme in Settings: Settings re-themes at once. (b) Back in the launcher the bars and carousel use the new palette; icons come from `/sd/share/icons/<theme>/<size>/`, or `iconcache` renders the missing ones and the carousel repaints. (c) After a reboot the theme is still the chosen one. (d) First boot after erasing `userdata`: the theme is `dune`. (e) No `alloc`/`ENOMEM`/stack canary in `klog` across (a)-(c). Also look for unreadable apps that mix literal colours with a light theme, and record the sizes above. |
| SETTINGS-07 ([spec](specs/SPEC-settings-07-input-prefs.md), ADR 042 amendment) | M + T | T: (a) Settings → Input → wheel inverted, then the launcher: one detent moves one item the other way, and waves' latched pan flips too. (b) hold 1000 ms: a 700 ms knob hold validates and a 1000 ms hold opens the action menu in wifi; 400 ms: a 500 ms hold opens it. (c) both choices survive a reboot. (d) "board" restores 600 ms and the wiring direction. M: the Input panel offers no editable row, launcher/settings/files navigate as before, and no new `klog` deny line at any libinput app's start. |
| UI-ALPHA-01 (ADR 054 and 058 addenda) | T, M | T: after `dbt system deploy` with a wallpaper chosen, the bars are a translucent grey, labels have no box, icon corners show the wallpaper; with no wallpaper the bars are solid; the `frame:` line's `bg_us`, `bar_us`, `icon_us` against TEMBED-UI-02's. M: the launcher looks as before and its frame figures do not move. Owner's look at the bar opacity (`bar_pct`) per theme. |
| SETTINGS-08 ([spec](specs/SPEC-settings-08-wallpaper.md), ADR 054 addendum) | M + T | (a) With no `wallpaper` pref the launcher looks as before. (b) Settings → Wallpaper → the sample: the launcher shows it behind the carousel on the category screen and on an app carousel, and the bars, labels and icons stay readable under `dune` and `nord-light`. (c) Several fast moves on the knob or keys leave no garbage and each repaint finishes: record the time per notch. (d) With the file deleted, or no SD at boot, the launcher shows the plain background and does not crash. (e) After a reboot the choice is still there. (f) No `alloc`/`ENOMEM`/stack canary/end-of-stack watchpoint in `klog` across (a)-(e). Measure the CardPuter `settings` and `launcher` sizes (not measured at delivery) and check the launcher `.bss` stays within +128 B of 11872. |
| SHELL-SPAWN-01 ([spec](specs/SPEC-shell-spawn-01.md), ADR 059) | M + T | Board run 4 (3b864637): all pass on the CardPuter and T-Embed except M11. **M11 met 2026-12-18** (main `140cd52e`, `cardputer-full`): with `wifi_daemon` up and associated (`WiFi driver initialised`, `connected`, no `internal RAM tight`), `stop launcher` / `start launcher` relaunches it; INTERNAL free 78100 B, largest 36864 B; arena free 3640 B. Ctrl-C on a foreground `poll_smoke` gives 130. |
| SETTINGS-04 ([spec](specs/SPEC-settings-04-backlight.md), ADR 056) | M + T | AC20: Settings → Brightness shows visibly distinct steps with no flicker and no audible whine (M: 10, 50, 100; T: 10, 30, 60, 100; if the T steps cycle erratically switch its `display.backlight.mode` to `pwm`). AC21 (M): save 30 %, launch `gfx_demo`, the panel stays at 30 %. AC22: save 30 %, wait for screen-off (60 s), a key/detent/button wakes it at 30 %. AC23: save 30 %, reboot, the splash is already at 30 % with no 100 % flash; after erasing `userdata`, boot shows 100 %. AC24: no `alloc`/`ENOMEM`/canary in `klog`, the `duneos_pwr` stack high-water mark recorded, and M `/board.info` `heap_free` at most 1 KiB below main before and after. |
| ASSETS-01 ([spec](specs/SPEC-assets-01-flash-minimal-sd-assets.md)) | M + T | `cardputer-full` / `t-embed-gfx` with an SD from `dbt system deploy`: splash logo, per-app and category icons read from the SD, SD and flash apps listed together. Card removed: still boots to the launcher, procedural splash, `settings` listed, `reboot` and `usbmode` work. Also confirms `t-embed-gfx` flashes. |
| DUP-02 ([spec](specs/SPEC-dup-02-st7789-shared-layer.md)) | M + T | launcher, waves, gfx_demo: correct colours (red is red), no shifted rows/columns, same orientation as before; CardPuter now also gets `RAMCTRL`. |
| DUP-05 ([spec](specs/SPEC-dup-05-known-yaml-writer.md)) | M | `iw join` adds a network; wifi lists it as known and joins without a psk prompt; add a second and Forget one; after reboot `/data/wifi/known.yaml` is exactly right and wifi_daemon reconnects. Settings' known count matches. |
| DUP-01 criterion 16 | M | The launcher grid before/after the shared ELF reader. |
| RESET-01 ([spec](specs/SPEC-reset-01-usb-touch-recovery.md)) | M + T | B1: from a normal boot `dbt reboot --download` reaches the ROM port (303a:0009), then `dbt flash kernel` and `dbt system flash` reflash. B2: after `run test_block` `usb_shell` echoes nothing, `dbt reboot --download` still reaches the ROM port with no physical action, then the reflash works. B3: same blocked state, plain `dbt reboot` brings DuneOS back and `usb_shell` answers. B4: opening the CDC port at 115200 in a terminal and closing it 10 times, and esptool's reset sequence against the CDC port, reset nothing. No stack-overflow or end-of-stack watchpoint report. |
| BRICK-01 ([spec](specs/SPEC-brick-01-no-unrecoverable-board.md)) | M | **Partial 2026-12-18** (headless, main `140cd52e`, `cardputer-full`; kernel `--build-only` passes): `run test_hang`: the CDC port dropped about 8 s after the command and came back 1 s later by itself, `usb_shell` answers, klog `previous reset: task watchdog — starved: IDLE0; CPU 0: 'test_hang' prio 2`. `run test_crash` `$?` 1, prompt back, no reboot. `test_hardening` run six times: step 4 `exited (code 125)` after `[KERN] WDT: app 'test_hardening' timeout`, step 3 127, no reboot (step 2, divide by zero, exited 0 instead of 127). 2 min idle in the launcher, launches from `/bin` and `/sd/apps`, a 754320 B `cp` on `/sd`: no reboot. Open: the liveness hook (menuconfig build) and the 20 MB MSC copy (owner). |
| USB-04 ([spec](specs/SPEC-usb-04-tembed-usb-drive-safe.md)) | T | Flash `t-embed-release` over JTAG one last time (`dbt flash kernel` + `dbt system flash`). With the launcher on screen, the PC copies a file of at least 20 MB to the drive and reads it back with an identical checksum; then `reboot download` from the CDC shell and `dbt flash kernel` + `dbt system flash` reflash the board. No button press, no disassembly, no watchdog reboot in `klog`. |
| USB-04 | M | A 20 MB MSC copy and its read-back still work (regression of the shared MSC code: `--wrap` callbacks, SD command-stream lock). No stack-watchdog report. Superseded in the default config by SD-BUSY-01: only meaningful with `usb.msc` set. |
| SETTINGS-05 AC12-AC17 ([spec](specs/SPEC-settings-05-sd-card-panel.md), ADR 055) | M + T | Panel info (AC12), Eject then Remount five cycles (AC13), T-Embed display and CC1101 still work after each (AC14), busy refusals with an fd or an MTP session open (AC15), Format of an 8 GB or larger card with no watchdog reboot (AC16), LEG-37 stack run across all of them (AC17). Exact wording: the spec's "Acceptance record (board-run wording)". |
| SDTOOL-01 ([spec](specs/SPEC-sdtool-01-sd-shell-command.md), ADR 055 addendum) | M + T | (a) M, with the card that cannot be mounted today: `sd info` says `unmountable`; `sd format --yes` exits 0; `ls /sd` lists the empty root; `sd info` says `mounted` with FAT type, size, free space and cluster size. (b) Both: with an MTP session open on the PC, `sd eject`, `sd remount` and `sd format --yes` each exit non-zero naming the MTP holder, and `sd info` shows the session. (c) Both: `sd eject`, `sd remount`, `sd info`, the T-Embed display and CC1101 still working after each step. (d) Both: `sd format --yes` from `usb_shell` with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed: no watchdog reboot, no stack watchpoint (LEG-37, the format now runs on the shell's task). |
| SD-BUSY-01 ([spec](specs/SPEC-sd-busy-01-quiet-sd-while-host-owns.md)) | T + M | CardPuter build, then enumeration on both boards (the transport has never run: [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Limits and untested areas"). The PC opens the board over MTP and copies a 20 MB file to `/sd` and back with an identical checksum. During the copy the launcher still lists SD apps, an SD app launches, and the board writes a file under `/sd`. No sdmmc error in the CDC console, no watchdog reboot. `reboot download`, then reflash, without touching the board. |
| MTP-02 ([spec](specs/SPEC-mtp-02-stable-handles.md)) | T + M | On both boards, PC on USB, headless, a card of about 755 files or more (ICONS-02 icon cache, 11 themes): (1) the CardPuter kernel builds with no new warning in the MTP files; (2) enumeration is still CDC + MTP and `mtp-detect` shows no PTP warning, VendorExtensionID 6 and model "DuneOS Storage"; (3) `mtp-files` then `mtp-getfile` of `/board.info` and 3 icons of 3 themes succeed, none answers 0x2009, SHA-256 matches; (4) gvfs browses three icon directories, `/board.info` and `/apps` with no EIO; (5) whether `gio mount mtp://DuneOS_DuneOS_Storage_000001/` opens is recorded; (6) a 20 MiB SendObject then GetObject has the same SHA-256, write at least 150 KB/s, read at least 90 % of 270 / 201 KB/s; (7) during it the board writes under `/sd` and the launcher launches an SD app, with no sdmmc error and no watchdog or liveness reboot; (8) the `usbd` stack high-water mark is recorded and the end-of-stack watchpoint is silent (LEG-37); (9) free internal heap on the CardPuter with a session open, before and during a transfer; (10) `reboot download` and reflash without touching the board. Results in [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Board run (MTP-02)". |
| DEPLOY-01 ([spec](specs/SPEC-deploy-01-mtp-msc.md)) | T + M | On both boards in MTP mode, no target argument: (1) `python3 tools/dbt.py system deploy` sends the whole profile SD tree, 0 failed, exit 0, time recorded; (2) a second identical run sends 0 and skips every file; (3) after one rebuilt app a run sends exactly the changed files; (4) after a reboot the launcher lists and launches the deployed SD apps; (5) if a `usb.msc` build is cheap to flash, `dbt system deploy` with no argument finds the MSC drive and writes to it. Results in [`docs/dev/usb-mtp.md`](docs/dev/usb-mtp.md) "Board run (DEPLOY-01)". |
| SETTINGS-03 ([spec](specs/SPEC-settings-03-board-info.md)) | M + T; `kincony-A16` | `cat /board.info` seen 2026-12-18 (main `140cd52e`, M and T, `*-release` and `*-full`): `version: 0.10.0` (the row's 0.5.0 predates the version bumps), `sd_slot`, `battery`, `wifi`, `backlight` all `true` on both. Open: About shows the kernel version; M with `battery_daemon` stopped: Battery "service off"; no card: `/sd` "no card" (owner's eyes); LEG-37 display-less frame on `kincony-A16`. Q9 sign-off pending. Figures: spec Measurements. |
| GFX-AUTO-01 ([spec](specs/SPEC-gfx-auto-01-banded-draw.md), ADR 058) | M + T | Run 2026-12-16 passed (see spec); owner visual check passed 2026-12-16; open: radar on T-Embed. |
| PSRAM-EXEC-01 ([spec](specs/SPEC-psram-exec-01-study.md), ADR 057) | T | Default-on board run passed 2026-12-16 (`docs/dev/psram-app-exec.md`). Not measured yet: a launcher median of 5 restarts, a like-for-like load-time table, and the LEG-37 run of the load path on `main_task`. |
| VFS-NATIVE-01 S3 ([spec](specs/SPEC-vfs-native-01.md) AC16-AC20, ADR 062 S3, ADR 013 addendum) | M + T | **Passed 2026-12-18 except AC17** (headless, main `140cd52e`, `*-full`): R1 three boots each, `VFS ready (/ /data /sd /tmp /dev)`, boot-stack peaks M 4452/4372/4388, T 4440/4520/4440 of 5632 (above the 4324/4408 references, at least 1112 B free), INTERNAL free M 140176 B, T 231543 B, no `NO_MEM`; T boot 2 of 3 started neither `launcher` nor `battery_daemon`: `splash` exited before init queued its `after: splash` services, and nothing releases a service whose predecessor already exited (`init.c`). R3 `poll_smoke` windows `timeout` when idle, `kill` while blocked in `poll()` `stopped at a safe point after 101-103 ms`. R4 the TWDT-01 repro three times then 10 kill/relaunch cycles of launcher/settings/wifiscan on each board: no reset, no forced stop, no `no free waiter`. R5 both boards: associated, `tcp_client` gets `HTTP/1.1 200 OK`, `ping` 4/4; `sock_smoke` (PC peer to the board on :5555) reports `[0] socket, 1 bytes`, `[1] timeout`, `[2] socket, 1 bytes`, `poll(POLLOUT) r=1 revents=0x4`, and `kill` while `blocking in select on socket` stops it at a safe point (0-2 ms). AC17 not reached: `tcp_client` ends within about 1 s, so 20 `run -b`/`kill` pairs found it already gone; a run after them is not refused (no `EMFILE`/`ENFILE`). Open: AC17 with a client that holds its connection. Not counted: the T-Embed radar watchdog reset (TLSF-01 row). |
| 24.12 spidev and termios ([spec](specs/SPEC-24-12-spidev-termios.md), ADR 019) | M + T | **Partial 2026-12-18** (headless, main `140cd52e`, `*-full`): both boards boot three times with `/dev/spidev1.0 registered`, no `driver table full`, no end-of-stack report. M: `gfx_demo` `kill` stops at a safe point after 11 ms and a relaunch works (it exits by itself after a few seconds, code 0); `g_shell` and `gfx_demo` run together with no `conflict` line when `wifi_daemon` is stopped; with `wifi_daemon` up `gfx_demo` is refused (`alloc failed: exec pool 3228 B (largest free extent 3192 B)`). `g_shell` logs `syscall: ptr ... outside app 'g_shell' bounds — EFAULT` once. T: `ls /sd` works during `subghz_scan`; `kill subghz_scan` stops at a safe point (0 ms), relaunch works, no `forced after`. M `/board.info` `heap: 306488`. Open: everything that needs eyes or hands (drawing, screen-off/wake, `subghz_scan` chip identity on screen, `uart_echo` jumper, LD2450 targets, T `/dev/uart0` loopback), and the `heap_free` comparison against a `main` figure. |
| N4 (ADR 013 addendum, ADR 060 addendum; ABI 8) | M + T | **Headless part passed 2026-12-18** (main `140cd52e`, `*-full`, both boards): boot and launcher; `run poll_smoke` idle windows `[0] timeout`, `[1] timeout`, `[2] timeout` (poll returns 0); `run -b poll_smoke` then `kill` while it waits with no timeout: `stopped at a safe point after 101-103 ms`, no forced stop; Ctrl-C on the foreground run gives 130; `wifi_daemon` connects on both. No Backtrace, liveness reset or watchdog in these sections. Open: the key/dial windows (1 with `POLLIN`) and an input app by hand (owner). |
| LAUNCHER-03 (ADR 068) | M + T | LEG-37: link set and stack depth changed. Kernel and sysbin from `140cd52e`, then the branch, same SD and theme: category screen and first carousel `dbt screenshot` identical; launch and exit reopens on the app; T-Embed `g_shell` asks "Run anyway?" (Back cancels, OK launches); deleting a theme's SD icons starts iconcache once and repaints; no stack report in `klog`. Partial 2026-12-18 (headless, *-full, baseline origin/main `88b3ad30` on the same SD): 3 cold boots each to the launcher, boot stack peak M 4420/4372/4452, T 4440/4456/4440 of 5632, no reset record, 0 alerts; category screen `dbt screenshot` pixel-identical to main on T (only the battery cell differs, battery_daemon was down on the main capture) and on M in 1 of 3 captures (the other 2 had the status-bar title cut to `Dun`/`Dune`; main gave 4 of 4 identical captures, while main's own launcher was also caught half-drawn once that night, a label cut to `W`, so this looks like capture timing but is not proven); M: `rm -r` of the theme's SD icons and a reboot start iconcache once (exit 0), the 72 icons come back; launcher stack M 3872/5840 B; `test_crash` returns to the prompt. Open (needs owner): first carousel capture, launch-and-exit reopen, T `g_shell` "Run anyway?", the repaint after iconcache by eye. |
| SDK-SLIM-01 ([spec](specs/SPEC-sdk-slim-01.md)) | M + T | LEG-37: every app's bytes change. Three cold boots each board; launcher, settings (beside launcher + WiFi on M), files, snake, tetris, waves, wifi, gfx_demo, i2cscope; status bar battery cell, text and rotary/keyboard navigation unchanged. Passed 2026-12-18 (headless): 3 boots each, boot stack peak 4372-4456 B, no alert; every app listed starts (gfx_demo runs its 6 s demo and exits 0), settings beside launcher + WiFi on M; ping OK; `test_crash` returns to the prompt. Not checked: the screen by eye, navigation. |
| SDK-SLIM-02 ([spec](specs/SPEC-sdk-slim-02.md)) | M + T | LEG-37, end-of-stack watchpoint armed: 3 cold boots, no alert; Settings → `nord-light`, reboot: launcher, settings, files, wifi, snake, tetris start in it, icons from `/sd/share/icons/nord-light/`; back to `dune`; `, ; _ g j p q y *` unchanged; T: launcher labels over the wallpaper unchanged; M: settings beside launcher + WiFi; `run test_crash` returns to the prompt. Partial 2026-12-18 (headless, `*-full`, sysbin with `/share/themes.bin` flashed from the branch merged with main `9e2e720f`): 3 cold boots each, boot stack peak M 4452/4372/4372, T 4520/4456/4440 of 5632, no reset record, 0 alerts (T boot 2: `launcher` and `battery_daemon` never started, `'splash' exited` logged before their deferral, the INIT-AFTER-01 race, also on main). `theme: nord-light` written to `/data/settings/prefs` as settings does, reboot: launcher, settings, files, wifi, snake and tetris start on both boards and `dbt screenshot` shows them in nord-light (tetris keeps its dark playfield), the launcher icons switch with the theme; `dune`, then the owner's theme, set back the same way. M: settings and files (a file named `_,;gjpqy*` at the top of the list) pixel-identical to main below the status bar, whose only difference is the battery and clock cells; settings starts beside launcher + `wifi_daemon` (internal free 53412 B, largest 31744 B). `test_crash` returns to the prompt. Not checked: T labels over the wallpaper against main (the T-Embed had no shell for the main capture), and which file the launcher opens (no log line names the icon path). Note: `dbt system deploy --profile` copies whatever each app's `build/` holds, so a deploy after building the other board puts that board's `.dap` files on the card (files, snake and tetris then exit 10 on M); this run redeployed after a CardPuter `buildall`. |
| PORT-P4-01 ([spec](specs/SPEC-port-p4-01-guition-headless.md), ADR 072) | Guition P4 | **Run 2026-12-18** (USB 3-1, headless): R1-R3, R5-R7 passed, R4 not met (no SD); the run fixed `.sdata`/`.sbss` in RISC-V apps (`-msmall-data-limit=0`) and declared `main_task_stack: 5120`. Transcript in the spec, "Board run 2026-12-18". |
| PORT-P4-02 ([spec](specs/SPEC-port-p4-02-sdmmc.md), ADR 055 and 072 addenda) | Guition P4 | R1-R6, R8, R9 passed 2026-12-18 (`SD mounted at /sd — SDC 1.9 GB, 4-bit, 20000 kHz`); R4 passes at 71f3ea86 (the slot is rebuilt per card), LEG-37 run of the `ls` change passed on the CardPuter and the T-Embed (3 boots each, supervisor stack peak 3748 of 7168 B at most). R7 hot pull passed; remount after a re-insert and `ls` on a dead card were fixed afterwards (723ac727), **board re-run pending** with the card-out boot. Full record in the spec. |
| PORT-P4-03 ([spec](specs/SPEC-port-p4-03-dsi-display.md), ADR 075) | Guition P4 + M + T | AC16 R1-R6 passed 2026-12-18 (flush 16.8 ms full / 1.4 ms rect, deferred flip, 60.06 Hz, free 542127 B; see spec), AC17 H1-H6 by eye, then LEG-37 on M (3-2) + T (3-4): 3 boots, `gfx_demo`, `splash`, `launcher`, `settings`, `snake`, `tetris`, `run test_crash`, no canary/watchdog. Lane rate 500/34; 750/28 is a YAML edit. |
| PORT-P4-09 ([spec](specs/SPEC-port-p4-09-audio.md)) | Guition P4 | Owner only: H1 a tone is audible and clean, H2 the PA raises without a pop, H3 the mic picks up speech. Run a build without `DUNEOS_AUDIO_PA_HOLD_OFF`; agree the sound first. The headless run (`tests/board/guition-audio.yaml`) passed 2026-12-19. |
| PORT-P4-10 ([spec](specs/SPEC-port-p4-10-companion-firmware.md)) | Guition P4 | R2-R4 passed 2026-12-19 (read-only); R6-R8 owner (first C6 update). |
| M5CORE-01 ([spec](specs/SPEC-m5core-01-board.md)) | M5Stack Core (`/dev/ttyUSB0`), T-Embed (3-4), CardPuter (3-2) | Headless AC16 **passed 2026-12-20** (`tests/board/m5core-01.yaml`, 21/21, three boots: the four services, `0x68`/`0x75` on I2C0, `charge: 100%` on USB, klog clean, no `gpio_pullup_en`/`spi_bus_add_device`/`ESP_ERR_NO_MEM` in the capture; boot-stack peak 4288/4176/4224 of 5632, recorded in `WORST_PEAK`). LEG-37 smoke on the T-Embed **passed 2026-12-20** (`tests/board/smoke.yaml`, 8/8, `t-embed-default` built from this branch). **Open: the same smoke on the CardPuter (`--usb 3-2`, board not connected at the time); owner AC17: the launcher shows the theme's true colours, the panel is upright and fills the screen, A and C move, B opens, holding A or C goes back, holding B opens the menu, the board is silent from power-on.** |
| BALA-01 ([spec](specs/SPEC-bala-01-balancing-app.md)) | M5Stack Core with the M5Bala base (`/dev/ttyUSB0`) | **Declared deviation (Q17):** the dead-zone lift of the motor command goes through a 19.5 ms lag (`LIFT_TAU_S`), not "no output filter"; the unfiltered lift chatters the simulated plant. **Headless klog steps:** the Core's klog ring is in DRAM, so the script reads a plain `klog` per boot. **Headless AC31:** the 2026-12-20 run found two faults, fixed: `bala` (35.3 KB of code, down from 37.3 KB with the unused identification code kept out of the image) cannot load beside the launcher (24 KB free), so the script stops the launcher first; and `/tmp/bala.txt` stayed empty because `/tmp` refuses a new file below its 32 KiB reserve once bala holds its pool, so the script creates the file before `run -b bala`. **Rerun passed 2026-12-20** (37/37, motors off; figures in the spec, AC41). H6 `free` is −3028 B, of which −2116 B is a plain launcher stop/start: the restarted launcher's heap falls back from the fragmented arena to the kernel heap. That fallback is an open supervisor finding, not bala's. `tests/board/bala-headless.yaml` in one `dbt shell script` session, motors never enabled; paste the transcript here (probe, timing max <= 5000 us, 60 s run with `overruns 0` and `i2c_err 0`, `stop` and `kill` each logging `bala: motors 0 (stop)`, `bala_safe: base zeroed` on three boots, a clean klog). **Owner sessions, owner at the bench, AC32-AC37:** O0 signs and model measurements motors off (`motor_sign`, `swap`, `yaw_sign`, `imu.axes`, wheel radius, pendulum length), O1 wheels in the air (Wheel test, BACK, `stop bala`, 40 degree cut-off stop within 100 ms), O2 balance 60 s and recovery, O3 steps and the 180 degree right turn, O4 trim and save, O5 reset with the wheels running (record the time from reset to stop). No automated step enables the motors. **LEG-37 (the `/dev/klog` write, which changes what every board links):** 3 cold boots with `free` and a clean `klog` on the M5Stack Core (`/dev/ttyUSB0`), the T-Embed (USB 3-4) and, when connected, the CardPuter (USB 3-2), plus a `write()` to `/dev/klog` from an app showing `[I][<app>] ...`, before merge. |
| SUBGHZ-03 ([spec](specs/SPEC-subghz-03-raw-capture.md), ADR 071) | T (M: non-regression) | AC12/AC13 headless over `usb_shell` on `t-embed-release`, `subghz_replay` deployed: ten `run subghz_replay selftest` print `ok` with `matched >= 18`, `free` within 1 KiB, no canary/watchpoint/`alloc failed`/watchdog line; one UI record kept and one discarded. **Rerun 2026-12-18 (headless, merged with main `93e43421`, devfs table 40):** `/dev/lirc1` and `/dev/ttyUSB0` registered, no `driver table full`, `usb_shell` answers. AC12/AC13 headless **passed**: ten `run subghz_replay selftest` print `ok runs=20 matched=19`, exit 0; `selftest.sub` has the RAW header, `Frequency: 433920000` and a `RAW_Data:` line; internal `free` 231063 then 230979 B; 0 alerts, no `alloc failed`, no watchdog line. **AC10 failed:** `launch mem` reads data 18956 B (ceiling 18432) and stack 6880 B (spec: 8192); exec 12924 B and heap 32768 B are within. 3 boots: boot stack peak 4520 of 5632, 0 alerts, `test_crash` returns. The UI record path (AC13) and AC14 need a person. |
| SUBGHZ-04 slices 1+2 headless run ([spec](specs/SPEC-subghz-04-flipper-parity.md)) | T + M | **Passed 2026-12-19** (headless over `usb_shell`, merged main): T-Embed smoke 8/8, 3 reboots clean, boot-stack free 1032-1096 B; `selftest: ok runs=20 matched=19` (twice); `noisetest: ok overflows=0 words=2947 edges_per_s=294`; `txtest: ok samples=5000 expected_us=2496500 measured_us=2498956 out_of_band=-22` (+0.098 %); internal free delta 100 B. CardPuter smoke 8/8, 3 reboots clean, boot-stack free 1132-1180 B, splash exit now logged at info. Owner BR1, BR3 and BR7 still pending. |
| SUBGHZ-04 slices 3+4 ([spec](specs/SPEC-subghz-04-flipper-parity.md), ADR 071 addendum) | T | No kernel change: host and build gates only. Headless on `t-embed-full` with `subghz.dap` on the SD: `run subghz selftest` x10 prints `ok`, `run subghz noisetest` prints `ok overflows=0`, `run subghz txtest` prints `ok` (the arguments of `subghz_replay`, unchanged); `launch mem subghz` reports data, heap and stack in PSRAM. Owner, one bench session: BR2 Read decodes a static remote (a rolling-code one shows "rolling code" and no key to send); BR4 the Key file sent from Saved triggers the receiver; BR5 the Analyzer shows a frequency within 100 kHz of 433.92 MHz while the remote is held; BR6 Rename, Delete and Info on a saved file, then the file opens on a PC under its new name; BR8 the BR1 capture committed as `tests/host/fixtures/subghz/owner_remote.sub` and decoded by `test_sub_decode` (only if BR2 finds a static protocol). **Headless run passed 2026-12-19** (T-Embed, #254): `subghz selftest ok runs=20 matched=19`, `noisetest ok overflows=0 edges_per_s=332`, `txtest ok samples=5000 expected_us=2496500 measured_us=2498976 out_of_band=-22`, `free` identical before and after. Owner BR1-BR8 still pending. |
| SUBGHZ-04 ([spec](specs/SPEC-subghz-04-flipper-parity.md), ADR 071 amendment) | T | Slices 1+2. Headless, gates merge (LEG-37, kernel and HAL change on the T-Embed): `run subghz_replay selftest` x10 prints `ok`; `run subghz_replay noisetest` prints `ok overflows=0` with `free` within 1 KiB and no watchdog, canary or `alloc failed` line; `run subghz_replay txtest` prints `ok` (5000 samples in S +-1 %, band refusal); 3 cold boots with GPIO3 (strapping) untouched, boot-stack margin >= 844 B. Owner, one bench session with a 433.92 MHz remote: BR1 Read RAW with the default threshold gives a file with no noise tail and a positive first value; BR3 that capture, replayed, triggers the remote's own receiver (static-code remote); BR7 a file made on a Flipper opens and sends. BR2, BR4, BR5, BR6, BR8 need slices 3 and 4. |
Passed rows: [project/roadmap/board-runs-passed.md](project/roadmap/board-runs-passed.md).


Closed by the 2026-12-14 run (no longer listed): OSAL-02 board run 1, TLSF-02, TLSF-03, STACK-01,
SHELL-02, TMPFS-01..03, LOADER-01, SUP-03/03b/03c, DBT-FLASH-01/02 (bar Windows), 24.9.5, LEG-35, DUP-07/08.

Further open runs stay with their own entries: the INPUT-02/03a/03b/03c acceptance criteria, ENC-01 and
ENC-02, SETTINGS-01 AC9-AC14, the launcher categories (LAUNCH-01), BQ27220 on the T-Embed, and
the other board-gated items of §6bis and §6ter.

---

### M5CORE-01 — the M5Stack Core as a board

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 28 — Espressif RISC-V ports: ESP32-C6 + ESP32-P4

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 28.5 — ESP-IDF decoupling of the entry point, the build root, and dbt

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 34 — Network stack and wireless links — HIGH PRIORITY (owner, 2026-12-20)

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 29 — First non-ESP-IDF port: Flipper Zero (STM32WB55)

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 30 — Audio and multimedia

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 31 — Power and optimisation

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 32 — Security and ecosystem

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 33 — Future research

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).

### Phase 34 — Network ([ADR 078](docs/adr/078-third-party-stacks.md))

Moved to [project/roadmap/platform.md](project/roadmap/platform.md).
