Status: DELIVERED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/fs_perm.c, kernel/duneos_kernel/include/duneos/fs_perm.h, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/include/duneos/supervisor.h, kernel/duneos_kernel/include/duneos/abi.h, tests/host/test_fs_perm.c, tests/host/Makefile, apps/**/duneos.yaml, docs/adr/047-*.md, docs/adr/046-fs-write-at-call-time.md, docs/adr/011-threat-model.md, docs/adr/README.md, CLAUDE.md, ROADMAP.md, specs/SPEC-perm-02-read-and-device-bits.md, README.md, specs/SPEC-perm-02-read-and-device-bits.md, tools/dbt/tests/test_profile_service_cmds.py
Depends on: SPEC-perm-01-fs-write-enforcement
Priority: 2

# SPEC — PERM-02: FS_READ and device-node permission bits at call time, plus the confused-deputy decision
## Goal
Finish the call-time enforcement that PERM-01 started. FS_READ and the device-node bits get checked when the call is made, with PERM-01's per-task attribution and a pure decision that is tested on the host. The confused-deputy question gets an explicit decision, and every manifest under `apps/` is fixed so that nothing in-tree breaks.

## Context
(All paths are read from the worktree at origin/main, after PERM-01, EXIT-01 and SVC-01.)
- `kernel/duneos_kernel/src/fs_perm.c:29-46`: `duneos_fs_perm_check()` decides FS_WRITE only. It returns 0 early when the caller holds FS_WRITE (`:32`). A read-only open is always allowed (`:36-37`). `/dev/` is exempt for write-mode open only (`:23-27`, `:38`).
- `kernel/duneos_kernel/src/supervisor.c:1168-1178`: `duneos_supervisor_fs_permit()` short-circuits on `duneos_fs_perm_check(0, …) == 0` before calling `current_owner()` (`:1119-1149`, captured → slot → pthread key → none). The deny log is noinline/cold (`:1153-1159`, LEG-37).
- `kernel/duneos_kernel/src/api.c:92-101`: `api_open` is checked. `api.c:139` `api_opendir` and `api.c:265` `.stat = stat` are raw and unchecked. `api.c:318,325-327` cover launch, load and run_captured.
- `kernel/duneos_kernel/src/symbols.c` (ABI ≤ 2 path): `duneos_open` is checked (`:108`). `"stat"` is raw (`SYM`). `"opendir"`/`"readdir"` are `SYM_P(…, FS_READ)`, checked at load time only (`:216-217`). `"pthread_create"` is the raw one.
- `abi.h:48-60` defines the bits GPIO 1, UART 2, SPI 4, I2C 8, NET 16, FS_READ 32, FS_WRITE 64, BATTERY 128, INPUT 256, FB 512 and NET_RAW 1024. `DUNEOS_ABI_VERSION` is 3 (`:23`).
- Devfs nodes registered in-tree: `null`, `zero` (drv_null.c:19,24), `klog` (drv_klog.c:28), `shellpipe` (drv_shellpipe.c:39), `uart0`/`uart1` (drv_uart.c:39,62), `ttyUSB0` (drv_usb_cdc.c:202), `gpiochip0` (drv_gpio.c:158), `gpiochip<N>` (drv_gpiochip_pcf8574.c:168, drv_gpiochip_sx1509.c:206), `i2c-0` (drv_i2c.c:67), `spi-<N>` (drv_spi.c:269), `fb0` (drv_fb_st7789.c:161), `input/event0` (drv_input.c:196), `battery0` (drv_battery_adc_simple.c:77), `eth0` (drv_eth.c:89), `raw80211` (drv_raw80211.c:103), `logic0` (drv_logic.c:81). `/dev/usbserjtag` (apps/system/jtag_shell/jtag_shell.c:20) is an ESP-IDF VFS path, not a devfs node.
- Display stack: `sdk/display/gfx.c:42` opens `/dev/fb0` O_RDWR first. bspgen emits `CONFIG_DUNEOS_DRV_FB` only on PSRAM boards (`tools/duneos-bspgen.py:1027-1028`). When fb0 is absent, it falls back to `sdk/display/libst7789.c:59,153`, which opens `/dev/spi-<N>` and `/dev/gpiochip0`. The input code opens `/dev/input/event0` (`sdk/input/libinput_fd.c:24`, `sdk/game/libgame.c:19`). Ambient state is read from `/tmp` by `sdk/ui/ui_statusbar.c:28`, `bin/free`, `bin/battery`, and `sdk/log/dlog.c:31` (`stat("/sd")`).
- Launch callers: shell_core (`shell_cmds.c:187,267,289,302`) launches or runs captured any bin. `apps/user/wifi/wifi.c:124` launches wifi_daemon, which has NET; wifi itself does not. `bin/restart` and `bin/start` (both permissions 0) restart or start services by name.
- ADR 046 §2, §5 and Consequences, and ADR 011:7,26, describe FS_READ and device bits as load-time only.

## Scope
1. **FS_READ at call time.** Outside the `/dev/` exemption, these calls need FS_READ: `open` with an access mode that reads (O_RDONLY, or O_RDWR, see Q2), `stat`, and `opendir`. These are not gated: `fstat`, `readdir`, `closedir`, `read`, `lseek`, `ioctl` and `select` (they work on an already-obtained handle), and the kernel's own reads (`loader_load`, `supervisor_launch` reading a `.dap`). FS_WRITE does not imply FS_READ (Q1).
2. **Device-node bits at call time.** `open` of a `/dev/` path with no `..` component is decided only by the table below, whatever the flags. FS_READ and FS_WRITE are not consulted. Mutating operations on `/dev/` paths keep ADR 046 behaviour. `stat` and `opendir` on `/dev`, `/dev/` or any `/dev/...` path are not gated (Q9).

| Node name after `/dev/` | Required bit |
|---|---|
| `gpiochip<digits>` | GPIO |
| `i2c-<digits>` | I2C |
| `spi-<digits>` | SPI |
| `uart<digits>`, `ttyUSB<digits>`, `usbserjtag` (Q4) | UART |
| `fb<digits>` | FB |
| `input/<anything>` | INPUT |
| `battery<digits>` | BATTERY |
| `eth<digits>` | NET |
| `raw80211` | NET_RAW |
| `null`, `zero`, `klog`, `shellpipe`, `logic0` (Q4), any unmatched name | exempt |

3. **Attribution** is unchanged from ADR 046 §5. An unattributed task holds no bits and therefore can no longer read outside the exempt set (Q5). A refusal returns `-1` with errno `EACCES`, makes no VFS call, and logs one cold `klog_w`. `opendir` returns NULL in that case.
4. **Confused deputy:** no caller-holds-callee check on `supervisor_launch`, `loader_run_captured`, `start_by_name` or `restart_by_name`. The ADR documents why (Q8).
5. **Manifest audit:** the values in AC8.

## Acceptance criteria
- [ ] AC1 — The decision stays in `kernel/duneos_kernel/src/fs_perm.c`, which stays pure. `make -C tests/host test_fs_perm && tests/host/test_fs_perm` builds under the Makefile's `-Werror` with no ESP-IDF or FreeRTOS headers and exits 0. Every existing PERM-01 case in `test_fs_perm.c` still passes, unmodified in its expected result.
- [ ] AC2 — Host cases for FS_READ, each in `test_fs_perm.c`, on the paths `/data/a`, `/sd/a`, `/tmp/a`, `/bin/x.dap`, relative `a` and `/devx/a`:
  - `open(O_RDONLY)`, `stat` and `opendir` with perms `~FS_READ` → `-EACCES`.
  - The same calls with perms `FS_READ` → 0.
  - `open(O_RDONLY)` with perms `FS_WRITE` only → `-EACCES`.
  - `open(O_WRONLY|O_CREAT)` with perms `FS_WRITE` only → 0.
  - `open(O_RDWR)` → `-EACCES` unless the perms hold both bits (Q2).
  - `/dev/../data/a` with perms 0 → `-EACCES` for read-open, stat and opendir.
- [ ] AC3 — Host cases for devices. For every concrete name `null zero klog shellpipe uart0 uart1 ttyUSB0 usbserjtag gpiochip0 gpiochip1 i2c-0 spi-1 spi-2 fb0 input/event0 battery0 eth0 raw80211 logic0`, and for both `O_RDONLY` and `O_RDWR`:
  - perms 0 → 0 exactly for the exempt rows of the Scope table, and `-EACCES` for every mapped row.
  - perms = the row's bit alone → 0.
  - perms = all bits except the row's bit → `-EACCES` for mapped rows.

  Also: `stat` and `opendir` on `/dev`, `/dev/` and `/dev/input` with perms 0 → 0. Opening `/dev/gpiochip0` with perms `FS_READ|FS_WRITE` → `-EACCES`.
- [ ] AC4 — `api.c` no longer installs raw `stat` or `opendir`: `grep -nE '\.stat *= *stat,|return \(void \*\)opendir\(path\)' kernel/duneos_kernel/src/api.c` prints nothing. Both wrappers go through `duneos_supervisor_fs_permit` (or its successor), as `api_open` does.
- [ ] AC5 — ABI ≤ 2 parity (Q7): `grep -nE 'SYM\("stat", *stat *\)|SYM_P\("opendir", *opendir,' kernel/duneos_kernel/src/symbols.c` prints nothing. `"open"` keeps its call-time check.
- [ ] AC6 — LEG-37 discipline in `supervisor.c`. The deny-log function keeps `__attribute__((noinline, cold))`, and it is the only `klog_*` call reachable from the permit function. The file's diff against origin/main is confined to the PERM-01 block (`/* ----- PERM-01 …` up to `duneos_supervisor_pthread_create`), so it does not conflict with SUP-02.
- [ ] AC7 — The deny line names the app (or "unattributed task"), the operation and the path, plus the missing bit by its `abi.h` short name (`FS_READ`, `FS_WRITE`, `GPIO`, …). Verified by reading the format string in `supervisor.c`. `duneos_fs_op_name()` covers every new operation, and the host test asserts a non-`"?"` name for each.
- [ ] AC8 — Manifests: `grep -E '^permissions:'` gives exactly these values. Every other `apps/**/duneos.yaml` keeps its current value.
  - **FS_READ added:** `bin/cat` 32, `bin/du` 32, `bin/find` 32, `bin/free` 32, `bin/grep` 32, `bin/head` 32, `bin/sed` 32, `bin/tail` 32, `bin/wc` 32, `bin/battery` 160, `bin/mv` 96, `bin/rm` 96, `user/test_hardening` 96.
  - **UART added:** `system/usb_shell` 98, `system/uart_shell` 98, `system/jtag_shell` 98.
  - **Display, +SPI|GPIO|FB (Q3):** `user/drview` 805, `user/files` 805, `user/gfx_demo` 517, `user/g_shell` 869, `user/i2cscope` 877, `user/launcher` 869, `user/radar` 871, `user/settings` 805, `user/snake` 869, `user/splash` 549, `user/test_requires_psram` 805, `user/tetris` 869, `user/waves` 805, `user/wifi` 869.
  - **FS_READ added, found by the Builder's audit:** `bin/df` 32, `bin/gpio` 33, `bin/mkdir` 96, `bin/ping` 48, `bin/restart` 32, `bin/start` 32, `bin/stop` 32. Each reads its arguments from `/tmp/.exec_args` with `O_RDONLY` through `duneos_bin_args()` (`kernel/duneos_kernel/include/duneos/bin_args.h:42`); without FS_READ it runs with `argc == 0` (`gpio` is in AC12's list).
  - Inline `# FLAG | …` comments on those lines match the new value.
- [ ] AC9 — Confused deputy (Q8): `git diff origin/main -- kernel/duneos_loader/src/loader.c` is empty, and no permission check is added to the launch, run_captured, start or restart paths. The ADR states the decision and lists the in-tree flows that a caller-holds-callee rule would break.
- [ ] AC10 — The new `docs/adr/047-*.md` (Q6) has Status Accepted. It contains the FS_READ rules, the Scope device table verbatim, the `/dev` read semantics, the unattributed-task rule and the confused-deputy rationale. Cross-references are updated:
  - a new row in `docs/adr/README.md`;
  - ADR 046's last two Consequences bullets point to 047;
  - ADR 011 lines 7 and 26, the comment at `abi.h:48-49`, the CLAUDE.md mentions and `ROADMAP.md:1392` are corrected.

  `grep -rn "FS_READ is still load-time only" docs CLAUDE.md kernel` prints nothing. No `DUNEOS_ABI_VERSION` bump: `abi.h:23` stays 3.
- [ ] AC11 — Gates:
  - `idf.py build` for `m5stack-cardputer` passes with no new warning.
  - `python tools/dbt.py buildall` passes.
  - `make -C tests/host` builds and runs every host test green.
  - `python -m pytest tools/dbt/tests -q` passes.
  - `python tools/dbt.py system check` on the CardPuter's active profile reports 0 errors. New FB warnings are allowed and listed in the PR.
- [ ] AC12 — Post-merge CardPuter check, run by the PO and not a merge gate:
  - at the usb_shell prompt, `cat /init.yaml`, `ls /bin`, `find /bin`, `du /`, `wc /init.yaml`, `free`, `battery`, `gpio` and `klog` all succeed;
  - the launcher draws and starts snake and settings;
  - `klog` then shows no `denied` line;
  - no stack-overflow or watchpoint report on boot or during `find /`/`du /` (LEG-37).

## Out of scope
bspgen-generated files. `loader.c` (SUP-02 is editing it). The parts of `supervisor.c` outside the PERM-01 block (`restart_by_name`, `exit_msg_t`). New permission bits. Per-path or per-mount ACLs. Gating `ioctl`, `read`/`write` on held fds, sockets (still load-time NET), or `rename`'s destination. Any `DUNEOS_ABI_VERSION` bump. Making permissions a security boundary (ADR 011 stands).

## Risks
- **LEG-37.** Every non-`/dev` read-open, `stat` and `opendir` now runs `current_owner()`, which the PERM-01 short-circuit used to skip. That includes captured `find` and `du`, which recurse on the shell's stack. Only the CardPuter run (AC12) proves the headroom.
- **PSRAM boards.** If a display app lacks FB, `gfx.c` gets EACCES on `/dev/fb0` and falls back to driving `/dev/spi-N` behind the kernel fb driver. That is why Q3's default grants FB as well.
- **`dbt system check`** emits a soft FB warning for 14 display apps on the CardPuter (`capability_map.py` maps FB → `CONFIG_DUNEOS_DRV_FB`).
- **Out-of-tree `.dap` builds.** Builds on SD that carry old manifests start getting EACCES. There is no ABI bump to flag this, so only the `klog_w` line tells the user (same precedent as ADR 046).
- **Threads that lose reads.** Threads created through the ABI ≤ 2 raw `pthread_create` symbol (`symbols.c`), and any other unattributed task, lose reads they had under PERM-01 (Q5).
- **Unmapped device nodes.** A future driver with an unmapped name is silently exempt. The ADR must say that adding a devfs node means adding a table row.
- **Merge conflict with SUP-02** in `supervisor.c` and `supervisor.h`.

## Open questions
- Q1 — Does FS_WRITE imply FS_READ? The options are no (fix `mv`, `rm` and `test_hardening`, which `stat`/`opendir`), or yes (keeps PERM-01's `perms & FS_WRITE → 0` short-circuit).
  Default: no. The bits are separate in `abi.h`, the load-time `SYM_P("opendir", FS_READ)` already treats them independently, and the three manifests are fixed in AC8.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q2 — Does `open(O_RDWR)` on a non-`/dev` path need FS_READ as well as FS_WRITE, or FS_WRITE alone?
  Default: both, matching POSIX access-mode semantics. No in-tree app becomes non-functional after AC8.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q3 — Display apps can get their bits as (a) explicit SPI|GPIO|FB in each manifest, (b) bits derived by dbt from `capabilities: display`/`input` and ORed into the embedded manifest, or (c) SPI|GPIO only.
  Default: (a). The grant stays visible in `duneos.yaml` with no tooling change. FB avoids the PSRAM-board fallback hazard.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q4 — Should `/dev/usbserjtag` (an ESP-IDF VFS path, not devfs) and `/dev/logic0` (no matching bit; arguably GPIO) be mapped or exempt?
  Default: map `usbserjtag` to UART, because it is a serial console like `ttyUSB0`, which the need maps. Keep `logic0` exempt, per the need's "no bit → exempt" rule.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q5 — Should unattributed tasks also be denied reads, or should "may still read" from ADR 046 §5 be kept?
  Default: deny (fail closed, the same rule as FS_WRITE). The ADR records the change, and the `/dev` exempt nodes stay open to them.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q6 — New ADR 047, or an amendment to ADR 046?
  Default: ADR 047. It decides three new things, and ADR 046 gets pointer lines only.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q7 — Should the ABI ≤ 2 symbol table (`symbols.c` `"stat"`, `"opendir"`) get the same call-time checks?
  Default: yes, for parity, as ADR 046 did for `"open"`. The load-time `SYM_P` on `opendir` can stay or go.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q8 — Confused deputy. The options are (a) no check, documented; (b) the caller must hold the callee's bits, which breaks usb_shell (96) running `gpio`, `ping`, `ifconfig`, `input` and `battery`, wifi (352) launching wifi_daemon (NET), and the launcher starting anything; or (c) a new LAUNCH bit.
  Default: (a). Each callee runs with its own manifest, so the caller lends it no authority. What gets launched is bounded by the flashed image and the SD card, which `dbt system check` and ADR 011's provenance plan cover. (b) breaks the shell model, and (c) needs a new bit.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
- Q9 — Should `stat`/`opendir` on `/dev/...` be gated, by FS_READ or by the node's bit?
  Default: not gated. They touch no hardware, and `ls /dev` stays usable for discovery.
  Answer: default — applied under the PO's blanket approval of defaults for this cycle (PO, 2026-12-10).
