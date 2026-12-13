Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/include/duneos/fs_perm.h, tests/host/test_fs_perm.c, docs/adr/047-fs-read-and-device-bits-at-call-time.md, apps/**/duneos.yaml, ROADMAP.md, CLAUDE.md, tools/dbt/tests/test_devfs_rows.py, specs/SPEC-perm-03-console-vfs-paths.md, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/supervisor.h, docs/adr/README.md, .github/workflows/ci.yml
Depends on: SPEC-perm-02-read-and-device-bits
Priority: 2

# SPEC — PERM-03: map the ESP-IDF console VFS paths in the device-permission table
(Read from worktree `/home/naej/repos/DuneOS.harness-wt/perm-02-read-and-device-bits` at `f05be93`, which includes PERM-02. ESP-IDF source: `~/.espressif/v6.0.1/esp-idf/components`. The rgkb notes search for "permission device" returned no notes.)

## Goal

An app without `DUNEOS_PERM_UART` must not be able to open the console wire through the ESP-IDF VFS paths `/dev/console`, `/dev/uart[/<N>]`, `/dev/secondary` or `/dev/cdcacm`. Today these paths match no row of the device-permission table, so they are exempt. This spec also settles whether `/dev` names that match no row stay exempt or become fail-closed.

## Context

- `dev_node_perm()` (`kernel/duneos_kernel/src/fs_perm.c:54-78`) matches only the first real component after `/dev/`. Exact names and `<prefix><digits>` names match. Everything else returns 0 (`:77`). The UART row is `uart<digits>`, `ttyUSB<digits>` and `usbserjtag` (`:70-71`). `/dev/uart/0` has the first component `uart`, with no digits, so it is unmatched today.
- ADR 047 lists the table at `docs/adr/047-…md:34-45`. It names the hole itself at `:97-100` ("Known unmatched ESP-IDF VFS paths today: /dev/console, /dev/secondary, /dev/cdcacm … /dev/uart/<N>"). The header contract says "an unmapped node needs nothing" (`fs_perm.h:29-32`).
- The paths ESP-IDF v6.0.1 registers:
  - `/dev/uart` in `esp_driver_uart/src/uart_vfs.c:1090`
  - `/dev/usbserjtag` and `/dev/secondary` in `esp_driver_usb_serial_jtag/src/usb_serial_jtag_vfs.c:674,689`
  - `/dev/cdcacm` in `esp_usb_cdc_rom_console/vfs_cdcacm.c:524`
  - `/dev/console` in `esp_stdio/include/esp_stdio.h:15`. `console_open()` (`esp_stdio/stdio_vfs.c:64-75`) opens `/dev/uart/<N>`, `/dev/usbserjtag`, `/dev/cdcacm` or `/dev/null`, plus `/dev/secondary`.
  - The VFS prefix match respects path boundaries (`vfs/vfs.c:855-858`), so `/dev/consolex` does not reach `/dev/console`.
- Console per board:
  - `uart`: `boards/esp32s3-qemu/board.yaml:28`, `boards/esp32s3-qemu-psram/board.yaml:30`, `boards/kincony-A16/board.yaml:9`
  - `usb_jtag`: `boards/lilygo-t-embed-cc1101/board.yaml:33`
  - `none`: `boards/m5stack-cardputer/board.yaml:13`
- Where the check runs: `duneos_supervisor_fs_permit()` (`supervisor.c:1214-1226`), called from `api_open` (`api.c:92-101`) and from `duneos_open`/`duneos_stat`/`duneos_opendir` (`symbols.c:104-140`). `fopen` is not exported to apps.
- Kernel and ESP-IDF opens use raw newlib `open()` and are not gated. This covers boot stdio (`esp_libc/src/init.c:20` opens `/dev/console`, and its nested opens are in `stdio_vfs.c`). It also covers the loader's `/dev/null` placeholder and `/dev/shellpipe` (`loader.c:1868`, `:1990`) and `console_init()` (`main/main.c:39-54`). A spawned app's fd 0/1/2 are inherited from boot (`docs/qemu-test-bench.md:354-381`), not opened through the check.
- Initial audit, by grep over `apps/ sdk/ libdune/`: no source opens `/dev/console`, `/dev/uart/…`, `/dev/secondary` or `/dev/cdcacm`. The console-type devices actually opened are:
  - `jtag_shell` opens `/dev/usbserjtag` (`jtag_shell.c:20`, perms 98)
  - `uart_shell` opens `/dev/uart0` (perms 98)
  - `usb_shell` opens `/dev/ttyUSB0` (`usb_shell.c:17`)
  - `qemu_smoke` and `qemu_calloc` open `/dev/uart0` and `/dev/klog` (`qemu_calloc.c:69,254`, both perms 98)
  
  The `kincony-a16-default` profile runs `uart_shell` and bins. No in-tree QEMU profile exists; the bench runs `qemu_smoke`/`qemu_calloc` (`tools/dbt/qemu.py:37,41`).
- Devfs nodes registered in-tree: `null`, `zero`, `klog`, `shellpipe`, `uart0`, `uart1`, `ttyUSB0`, `gpiochip0`, `i2c-0`, `spi-<N>`, `fb0`, `input/event0`, `battery0`, `eth0`, `raw80211`, `logic0` (`drivers/**` `.name =`). No driver registers `/dev/disp0`; it appears only in comments in `gfx.h:8`, `st7789.h:32` and `launcher.c:9`.

## Scope

1. The pure decision in `fs_perm.c` and its header contract:
   - `open` of `/dev/console`, `/dev/uart` (and anything below it), `/dev/secondary` and `/dev/cdcacm` needs `DUNEOS_PERM_UART`.
   - The fail-closed rule from Q1 applies to names that match no row.
2. Host tests in `tests/host/test_fs_perm.c`.
3. Update ADR 047: table rows, the unmatched-name rule, and removal of the "Known unmatched" bullet. ADR 047 is updated in place; no new ADR.
4. An exhaustive audit of in-tree opens of `/dev` paths, recorded in the ADR. Manifests are corrected if the audit finds a miss.
5. No ABI bump.

## Acceptance criteria

- [ ] AC1 — `make -C tests/host test` passes. `test_fs_perm` asserts that `duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, p, f) == DUNEOS_PERM_UART` for `f` in {`O_RDONLY`, `O_WRONLY`, `O_RDWR`} and `p` in each of: `/dev/console`, `/dev/uart/0`, `/dev/uart/1`, `/dev/uart`, `/dev/secondary`, `/dev/cdcacm`. For each of those paths, it also asserts that `duneos_fs_perm_check(0, …)` and `duneos_fs_perm_check(~DUNEOS_PERM_UART, …)` return `-EACCES`, and `duneos_fs_perm_check(DUNEOS_PERM_UART, …)` returns 0.
- [ ] AC2 — The same suite asserts that the aliases `/dev//console`, `/dev/./uart/0`, `/dev/console/` and `/dev/secondary/x` need UART, the same as their canonical forms.
- [ ] AC3 — The same suite asserts that the existing rows are unchanged. The current `test_dev_nodes` table (`test_fs_perm.c:167-186`) passes without edits to its entries. `usbserjtag`, `uart0`, `uart1` and `ttyUSB0` still need UART; `null`, `zero`, `klog`, `shellpipe` and `logic0` need nothing.
- [ ] AC4 — Unmatched names, per the Q1 default of fail-closed:
  - The suite asserts that `open` of every name in the current `unmatched` list (`test_fs_perm.c:226-231`) and of `/dev/net/tap`, `/dev/disp0`, `/dev/consolex` and `/dev/uartx` returns `-EACCES` from `duneos_fs_perm_check(0xFFFFFFFFu, …)`. A manifest holding every bit is still refused.
  - `stat` and `opendir` of the same paths still return 0, so ADR 047 §3 is unchanged.
  - `unlink /dev/null` still follows ADR 046.
  - If Q1 is answered "stay exempt", this criterion is replaced by: those names return 0 with `perms 0`.
- [ ] AC5 — Every devfs node name registered in-tree (the `.name = "…"` hits under `kernel/duneos_kernel/src/drivers/`) appears in `test_dev_nodes` with its expected bit, or with 0 for an explicit exempt. Check: each `.name` value is present in `tests/host/test_fs_perm.c`.
- [ ] AC6 — `fs_perm.c` still compiles under the host Makefile's `-Werror` with no ESP-IDF or FreeRTOS include (`tests/host/Makefile:108-113`).
- [ ] AC7 — ADR 047:
  - The device table has rows for `console`, `uart/<anything>` (with `/dev/uart`), `secondary` and `cdcacm` → UART.
  - The "any unmatched name | exempt" cell and the "Known unmatched ESP-IDF VFS paths" bullet (`:97-100`) are replaced by the Q1 rule.
  - A Consequences entry records the audit: the command used and its result, naming each in-tree `/dev` literal that is opened and its row. It also states that kernel and ESP-IDF stdio opens (`init.c:20`, `stdio_vfs.c:64-75`, `loader.c:1868,1990`) are raw and not gated.
  - The `fs_perm.h:29-32` comment matches the new rule.
  - `git grep -n "unmapped node needs nothing\|any unmatched name" -- kernel docs` returns nothing.
- [ ] AC8 — Audit of apps, sdk and libdune:
  - Every literal `"/dev/…"` path that sources under `apps/`, `sdk/` and `libdune/` pass to `open()`, or build with `snprintf` (for example `libst7789.c:59`), maps to a mapped or exempt row.
  - Every app that opens a mapped node holds its bit in its `duneos.yaml`, including through the `$SDK` sources it lists and those its capabilities resolve to.
  - Any manifest found short is fixed in this change.
  - The list is recorded in ADR 047 (AC7). Expected result: no manifest change. If one is needed, it is named in the PR.
- [ ] AC9 — `git grep -n "fs_permit" -- kernel main` shows calls only in `api.c`, `symbols.c` and `supervisor.c`. No boot-time or loader stdio open has been routed through the check.
- [ ] AC10 — `git diff origin/main -- kernel/duneos_kernel/include/duneos/abi.h` is empty. `DUNEOS_ABI_VERSION` is unchanged.
- [ ] AC11 — `idf.py build` for the T-Embed board (`lilygo-t-embed-cc1101`) and for `esp32s3-qemu` passes with no new warning, using `python tools/dbt.py flash kernel --build-only` or the equivalent. `python -m pytest tools/dbt/tests -q` stays green.
- [ ] AC12 — The CI `qemu-smoke` job is green on the PR for both matrix legs (`esp32s3-qemu` and `esp32s3-qemu-psram`), with all assertions matched, including the `qemu_smoke` and `qemu_calloc` markers.
- [ ] AC13 (post-merge, T-Embed) — Boot `t-embed-default` and check:
  - `jtag_shell` reaches its prompt on the USB-Serial-JTAG port.
  - `cat /dev/console` returns at once with an error instead of blocking.
  - `klog` then shows `app 'cat': open /dev/console denied, no UART`.
  - `ls /dev` still lists the nodes.
  
  Record the result in the ROADMAP PERM-03 entry.
- [ ] AC14 (post-merge, kincony-A16, only if a board is available) — `uart_shell` reaches its prompt. This is not a merge gate.

## Out of scope

- Gating raw kernel or ESP-IDF opens: boot stdio, the nested opens in `console_open`, and the loader's `/dev/null` and `/dev/shellpipe`.
- Where a spawned app's fd 0/1/2 point (`docs/qemu-test-bench.md`, LEG-27).
- New permission bits. `logic0` stays exempt (PERM-02 Q4).
- `abi.h` and any ABI bump.
- bspgen-generated files and board YAML.
- Caller-holds-callee checks (ADR 047 §7).
- `stat` and `opendir` under `/dev`.

## Risks

- **Fail-closed regressions.** Any device opened by a name not in the table becomes `EACCES`, even with every bit. This affects a new driver added without a row, and IDF paths such as `/dev/net/tap` if `CONFIG_ESP_NETIF_L2_TAP` is ever enabled. The failure is loud (a deny line) rather than silent, and AC5 keeps the in-tree devfs list covered. Existence probes on missing nodes now see `EACCES` instead of `ENOENT`; the audit (AC8) must confirm that no in-tree probe branches on `ENOENT` for an unmatched name.
- **User-visible change.** From a shell, `cat`, `head` or `tail` on a console path are now refused, because those bins hold `FS_READ` only (`apps/system/bin/cat/duneos.yaml:4`). This is intended.
- **QEMU and Kincony consoles are UART.** An app holding UART can still open the primary console. This is intended: the bit is the authority, not a boundary (ADR 011).
- **Stack depth (LEG-37).** The change adds only string compares to an existing path, with no new frame or buffer on the allowed path. The fail-closed deny case must stay in the existing cold logger.
- **First-component matching.** Matching `uart` exactly, in addition to the `uart<digits>` rule, changes nothing for `/dev/uart0`; AC3 covers this.

## Open questions

- Q1 — Should `/dev` names that match no row become fail-closed? Options:
  - (a) Keep them exempt.
  - (b) Fail-closed: refused to every app, explicit exempt list = `null`, `zero`, `klog`, `shellpipe`, `logic0`.
  - (c) Fail-closed, but require UART for any unknown name.
  
  Default: (b). The hole PERM-03 closes reappears with every IDF path or driver added without a row. The audit shows no in-tree open of an unmatched name, and a refusal with a deny line is diagnosable, while an exemption is silent. Option (c) would give an unrelated bit meaning.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — What should the deny line say for a fail-closed name, given that ADR 047 §6's "no <bits>" has no bit to name? Options:
  - (a) `… denied, unmapped device`
  - (b) Reuse `duneos_perm_names`' `?` token.
  
  Default: (a). It tells the reader that the fix is a table row, not a manifest bit.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Should `/dev/net/tap` (ESP-IDF l2tap, not enabled in-tree) get a NET or NET_RAW row now, or fall under Q1? Default: no row. Under Q1(b) it is refused until a spec enables l2tap and chooses its bit.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should `/dev/cdcacm` and `/dev/secondary` be mapped even though no in-tree board enables the ROM CDC console or a secondary console (`CONFIG_ESP_CONSOLE_SECONDARY_NONE` on QEMU)? Default: map them to UART, as the need suggests. The cost is two string compares, and enabling either config would otherwise silently open a console wire.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should this change add a ROADMAP PERM-03 entry, like PERM-01 and PERM-02 (`ROADMAP.md:1382-1401`)? Default: yes, an open `[ ]` entry until AC13 passes on the T-Embed.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
