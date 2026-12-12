# SPEC-net-n4 — native VFS seam: `poll()` on `/dev` + `vfs.h` → int/-errno (shim-first, esp_vfs retained)

Status: APPROVED
Blocking questions: none
Files scope: kernel/duneos_kernel/include/duneos/vfs.h, kernel/duneos_kernel/src/vfs.c, kernel/duneos_kernel/src/vfs_dev.c, kernel/duneos_kernel/src/vfs_tmp.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c (or a new vfs_poll.c), kernel/duneos_kernel/include/duneos/abi.h, main/main.c, apps/user/poll_smoke/**, tests/host/**, specs/SPEC-net-n4-poll-and-vfs-int-errno.md, ROADMAP.md
Depends on: N1 + N2 + Phase 26 OSAL (all merged), only indirectly. Independent of N3 — may land before it.
Priority: high (Phase 27)

## Resolved decisions

- **Q1 — ABI: bump `DUNEOS_ABI_VERSION` to 6.** Additive and backward-compatible (loader rule `required ≤ kernel` → all existing `.dap` still load). Record it in `abi.h` like the v4/v5 entries, noting the exported `poll` now reaches `/dev` as well as sockets. This matches the project convention of recording exported-contract changes with a version entry.
- **Q2 — poll shim lives kernel-side** (new `duneos_poll` in `api.c` or a small `vfs_poll.c`, exported as `poll`), reusing the in-kernel `select`, so the pure mapping function is host-unit-testable and the future native-poll replacement is a one-file swap.
- **Q3 — AC9 vehicle:** a minimal side-loaded `apps/user/poll_smoke` (opens `/dev/input/event0` or `/dev/gpiochip0`, `poll(POLLIN)`, prints the wake), an ordinary `.dap`, runnable on both boards, deletable after validation.

## Context

ADR 013 (frozen) fixes the whole-phase target. **Lane split:** N3 = sockets/lwIP stack (vendoring, esp_netif removal, `struct netif`, socket routing). **N4 = the VFS/POSIX layer only**: the `vfs.h` public `esp_err_t`→`int`/-errno migration and `poll()` on `/dev`.

Measured on the tree: `select()` on `/dev` already ships via the `esp_vfs` `start_select`/`end_select` bridge + per-driver `readable()` (`vfs_dev.c:293-400`); the exported `select` spans `/dev` fds AND lwIP sockets. `poll` is currently exported as `lwip_poll` (sockets-only, `symbols.c:403`). `vfs.h` declares **7** `esp_err_t` functions (`duneos_vfs_init/deinit/mount_flash/mount_sd/mount_tmp/mount_dev/provision_flash` — ROADMAP:190 says "6", stale; the tree has 7), none exported; callers are `main/main.c` and vfs.c internals. The 4 EXPORTED vfs symbols (`duneos_vfs_list_mounts`, `duneos_fs_info`, `duneos_vfs_flash_available`, `duneos_vfs_sd_available`) already return `int`/`bool` — N4 leaves them untouched.

**Sequencing rationale (incremental, not big-bang).** A true native `duneos_vfs` that removes `esp_vfs_register` must own the whole process fd table, because exported `select()`/`poll()` must multiplex `/dev` fds AND lwIP socket fds in one call — the unified fd space esp_vfs provides today and that N3's socket rewrite will re-home. Removing esp_vfs before N3 would mean writing that multiplexer twice and risking every board's boot path at once. **N4 keeps `esp_vfs_register` and delivers `poll()` as a poll-over-select shim**: translate the `pollfd` array into the existing `select()` (already spans `/dev`+sockets), map ready `fd_set`s back to `revents`. Working `poll()` immediately, no mount/slot change, no esp_vfs removal. The wholesale esp_vfs→native `duneos_vfs` replacement is deferred to AFTER N3.

## Scope

- **`vfs.h` + impls:** migrate the 7 `esp_err_t` signatures to `int` returning `0`/`-errno` (ADR 001); drop `#include "esp_err.h"` from `vfs.h`. Translate internal ESP-IDF error returns to `-errno` at each DuneOS-facing boundary in `vfs.c`/`vfs_tmp.c`/`vfs_dev.c` (esp_err_t locals internal to a TU may stay; only the DuneOS return type changes). Update `main/main.c`'s `!= ESP_OK` call sites to `!= 0`/`< 0`, preserving the fatal-flash and USB-ordering semantics byte-for-byte.
- **`poll()` on `/dev`:** add a DuneOS `poll(struct pollfd*, nfds_t, int)` as a poll-over-`select()` shim (kernel-side; `struct pollfd`/`POLLIN`/`POLLOUT`/`POLLERR`/`POLLHUP`/`POLLNVAL` already in `duneos/socket.h:200-214`). Repoint the `poll` export (`symbols.c:403`) from `lwip_poll` to the DuneOS poll (same signature; drop `DUNEOS_PERM_NET` to none to match `select`, since it now also serves permission-free `/dev` I/O — mirror the `select` comment). Map `POLLIN`→readfds, `POLLOUT`→writefds, `POLLERR`/`POLLHUP`→exceptfds; preserve `select()`'s `/dev` read-readiness model.
- Factor the `pollfd`↔`fd_set` translation as a pure function with injected I/O so it is host-testable without ESP-IDF.
- **ABI:** bump `DUNEOS_ABI_VERSION` to 6 with an additive/backward-compatible note.
- **`apps/user/poll_smoke`:** the AC9 vehicle.

## Acceptance criteria

- AC1 — `grep -n "esp_err_t" kernel/duneos_kernel/include/duneos/vfs.h` zero hits; the 7 functions declared `int`; `vfs.h` no longer `#include "esp_err.h"`.
- AC2 — each of the 7 returns `0`/`-errno` in vfs.c/vfs_tmp.c/vfs_dev.c (no `return ESP_OK;`/`ESP_FAIL;`/`return err;` on a DuneOS-return path); the fatal-flash path returns a negative value `main.c` treats as fatal.
- AC3 — `main/main.c` boots with the new signatures; the ordering `drv_usb_preinit()` → flash mount (fatal) → `provision_flash` → data → sd → tmp → dev → `drv_usb_register()` → `launch_from_init_yaml()` is preserved byte-for-byte; only return-type/comparison changed.
- AC4 — the 4 exported vfs symbols unchanged (`git diff` on their signatures empty).
- AC5 — `symbols.c` exports `poll` bound to the DuneOS poll; `grep -n "lwip_poll" symbols.c` returns nothing.
- AC6 — a `tests/host/` test exercises the pure `pollfd`↔`fd_set` mapping: POLLIN/POLLOUT/POLLERR map to the right sets; a ready fd → right `revents`; `nfds==0` + timeout → `0`; invalid fd → `POLLNVAL`; returned count == number of fds with non-zero `revents`. Builds+passes via `tests/host/Makefile` and runs in CI host-tests.
- AC7 — no mount/slot change: `CONFIG_VFS_MAX_COUNT=12` unchanged; `grep -c "esp_vfs_register" vfs_dev.c` still exactly 1; no new esp_vfs/mount; `FLASH_MOUNT_POINT ""` unchanged.
- AC8 — `idf.py build` clean (no new warning) on BOTH `m5stack-cardputer` and `lilygo-t-embed-cc1101`; `python -m pytest tools/dbt/tests -q` green; `dbt qemu` smoke green.
- AC9 (hardware, manual, CardPuter AND T-Embed) — `poll()` on `/dev/input/event0` (or `/dev/gpiochip0`) with `POLLIN` blocks, returns `1` with `revents & POLLIN` on a keypress/rotary notch, returns `0` on timeout; klog shows no canary trip / no WDT reboot. (via `apps/user/poll_smoke`.)
- AC10 (hardware, manual, one WiFi board) — `poll()` on a connected TCP socket reports `POLLIN` on data and `POLLOUT` when writable (shim still spans sockets as the old `select` export did — no NET regression).

## ABI

Bump `DUNEOS_ABI_VERSION` 5 → 6 (Q1). Additive/backward-compatible; existing `.dap` (≤5) still load. Document the `poll` reach change in the `abi.h` version note.

## Out of scope

- Removing `esp_vfs_register`/`esp_vfs_littlefs_register`/`esp_vfs_fat_sdspi_mount` + native `duneos_vfs` fd table with native poll/select wait queues on `osal_sem` — **deferred, must follow N3** (unified `/dev`+socket fd space).
- Everything in ADR 013's socket/lwIP lane (vendoring, esp_netif removal, `struct netif`, `wifi_esp.c`, `drv_raw80211.c`, loopback `lo`, `duneos_netif_*`, VFS-sockets routing) — **N3**.
- Remaining Phase 27 hardware-DHI migrations (`vfs.c` SD `driver/spi_master.h`→`hal_spi.h`; `st7789_hw.c`) — separate items.
- The 4 already-`int`/`bool` exported vfs symbols and their consumers; `task.h`/`supervisor.h` (already migrated).
- bspgen-generated files.

## Risks

- **LEG-37** — vfs.c/vfs_dev.c/main.c link into every board; the migration touches the boot path. Return-type-only, not a refactor; no new boot-path struct locals (3584 B main_task stack). Hardware run on both boards (AC9).
- **USB-MSC-before-init ordering** — a recovery invariant (a `restart: always` service tripping its breaker must still leave CDC reachable for `dbt system flash`). A careless edit reordering or changing the fatal-flash decision breaks recovery on the CardPuter (no accessible UART/boot button). AC3 pins it.
- **poll-over-select fidelity** — the `/dev` select bridge models read-readiness only; `POLLOUT` on a `/dev` fd reports always-writable — acceptable, matches the bridge, document it. `DEVFS_MAX_SELECTS=4` now also bounds concurrent pollers; note it.
- **Slot budget / lwIP lazy fd-range** — unchanged by N4; any accidental mount re-triggers the `VFS_MAX_COUNT` exhaustion. AC7 guards it.
- **QEMU bench bound** — covers loader/VFS/boot, not device readiness; poll-wake is hardware-only (AC9/AC10).
