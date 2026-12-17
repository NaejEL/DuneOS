Status: PROPOSED
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs*.c, kernel/duneos_kernel/src/vfs/**, kernel/duneos_kernel/src/dev_select.c, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/api.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/sd_admin.c, kernel/duneos_kernel/src/drivers/usb/drv_usb.c, kernel/duneos_kernel/src/drivers/usb/drv_usb_mtp.c, kernel/duneos_kernel/include/duneos/vfs*.h, kernel/duneos_kernel/include/duneos/dev_select.h, kernel/duneos_kernel/include/duneos/dev_driver.h, kernel/duneos_kernel/include/duneos/poll.h, kernel/duneos_kernel/include/duneos/hal_flash.h, kernel/duneos_kernel/CMakeLists.txt, kernel/duneos_kernel/idf_component.yml, kernel/duneos_loader/src/captured_stdout.c, arch/xtensa_esp32s3/**, arch/xtensa_esp32/arch.cmake, main/main.c, sdkconfig.defaults, tests/host/**, tools/dbt/tests/**, docs/adr/062-native-vfs.md, docs/adr/013-network-architecture.md, docs/adr/060-stop-is-a-request.md, docs/dev/architecture.md, docs/dev/posix-conformance.md, docs/dev/usb-msc-shared-spi.md, docs/dev/usb-mtp.md, project/port-inventory.md, ROADMAP.md, CLAUDE.md
Depends on: SPEC-net-lwip-01-stack-decision (P7 and the option chosen; stage S3 only), SPEC-net-n3-kernel-owns-wifi-netif (#202; stage S3 only)
Delivered when: every stage's board run (R1-R8 below) has passed on the M5Stack CardPuter (no PSRAM) and the LilyGO T-Embed CC1101 (PSRAM), recorded in `ROADMAP.md` §6 "Pending board runs". Each stage is a separate PR and does not reach `main` before its own board run (LEG-37: it changes what both boards link on the boot path).

# SPEC — VFS-NATIVE-01: a native `duneos_vfs` replacing ESP-IDF's `esp_vfs` (Phase 27)

## Context

**Why now.** The owner's milestone decision of 2026-12-17 says a port is only worth doing on finished abstractions. That decision puts "the native `duneos_vfs` replacing `esp_vfs`" in front of Phase 28 and the ESP32-P4 port (`ROADMAP.md:1866-1886`). Phase 27 lists this item as open (`ROADMAP.md:1852`). N4 has already moved `vfs.h` to `int`/-errno (ABI 8, `ROADMAP.md:1851`). It also ships `poll()` as a shim over the esp_vfs `select()` bridge (`vfs_poll.c:50-97`). The ADR 013 addendum explains why the rewrite waited for the socket work: exported `select()`/`poll()` must wait on `/dev` fds and on sockets in one call (`docs/adr/013-network-architecture.md:148-150`).

**What `esp_vfs` owns today (origin/main):**

- **Fd table: global, owned by esp_vfs.**
  - It has `MAX_FDS = FD_SETSIZE` = 64 entries (IDF `esp_vfs.h:40`). The app ABI freezes `FD_SETSIZE 64` (`kernel/duneos_kernel/include/duneos/socket.h:174-189`).
  - The fd table is shared by every task. `captured_stdout.c:8-20` relies on this, and ADR 059 states it: "the fd table is global" (`docs/adr/059-shell-spawn-and-wait.md:25`).
  - Per-app reclaim is a 64-bit `fd_mask` per slot. It ignores fds 0-2 and fds ≥ 64 (`supervisor.c:2494-2510`).
  - Each backend keeps a second, local table: devfs has `DEVFS_MAX_FDS 32` (`vfs_dev.c:31-33`), tmpfs has `TMPFS_MAX_FDS 16` (`vfs_tmp.c:26-27`).
- **Mount table: esp_vfs slots.** Each mount costs one entry: `/` (LittleFS, base path `""`, `vfs.c:42,143-176`), `/data` (`vfs.c:188-215`), `/sd` (FatFS, `vfs.c:366-438`), `/tmp` (`vfs_tmp.c:379-405`) and `/dev` (`vfs_dev.c:410-437`). The console uses more, and lwIP registers its socket fd range lazily (`sdkconfig.defaults:132-137` raises `CONFIG_VFS_MAX_COUNT` to 12 after the `vfs_lwip.c` abort).
  - DuneOS keeps a second registry of 8 × 32 B for `ls /` (`vfs.c:58-97`).
- **libc syscall layer.**
  - `esp_libc` declares `_open_r`, `_read_r`, `_write_r`, `_close_r`, `_lseek_r`, `_fcntl_r`, `_stat_r` and the rest as weak aliases (IDF `esp_libc/src/reent_syscalls.c:39-56`). The `vfs` component defines them strongly (IDF `vfs/vfs_calls.c:920`).
  - Every kernel-internal libc file call reaches esp_vfs through that layer: `drv_usb_mtp.c`, `mtp.c`, `drv_shot.c`, `loader.c`, `supervisor.c`, `init.c`, `liveness_guard.c`, `main.c`.
  - Several app-facing exports also go straight to libc: `lseek`, `fstat`, `fcntl`, `ioctl`, `readdir`, `mkdir`, `rmdir` (`symbols.c:340-363`).
- **select().**
  - devfs uses the esp_vfs `start_select`/`end_select` bridge, backed by `esp_vfs_select_sem_t` (`vfs_dev.c:294-405`).
  - Only read readiness is modelled (`dev_driver.h` `readable`).
  - The kernel owns the 4 registrations (`DEV_SELECT_MAX 4`, `dev_select.h:17`) and reaps them per task after a delete (ADR 060 §1).
  - `duneos_select` wraps libc `select` with a stop point before and after (`symbols.c:89-95`).
  - ADR 060 notes that a forced delete inside `select` still leaks esp_vfs_select's own semaphore and fd sets (`docs/adr/060-stop-is-a-request.md:26`).
- **Sockets.**
  - `duneos_socket`/`duneos_accept` return lwIP fds in the esp_vfs range (`symbols.c:273-290`).
  - That range is `LWIP_SOCKET_OFFSET = FD_SETSIZE - CONFIG_LWIP_MAX_SOCKETS` = 64 − 8 = 56 (IDF `lwip/port/include/lwipopts.h:997`, `sdkconfig.defaults:106-112`).
  - It is registered by `sys_init()` → `esp_vfs_lwip_sockets_register()` with `ESP_ERROR_CHECK` (IDF `lwip/port/freertos/sys_arch.c:419`, `vfs_lwip.c:137`).
  - NET-LWIP-01 P7: the native VFS must own socket fds itself, not through `vfs_lwip.c` (`specs/SPEC-net-lwip-01-stack-decision.md:70`).
- **Filesystems through esp_vfs adapters.**
  - `esp_vfs_littlefs_register` (joltwallet component, `vfs.c:152,205`).
  - `esp_vfs_fat_sdspi_sdcard_init` / `_mount_initialized` / `_sdcard_unmount` / `_format_drive` / `_info` (`vfs.c:115,382,415,557,640,688`), and `drv_usb_mtp.c:153` (`esp_vfs_fat_info`).
  - The `third_party/littlefs` submodule is declared (`.gitmodules:4-5`) and compiled nowhere. `kernel/duneos_kernel/CMakeLists.txt:85-91` notes "second copy; unify".
- **ESP-IDF consumers that register their own esp_vfs entries.**
  - `uart_vfs_dev_use_driver` (`arch/xtensa_esp32s3/hal/hal_uart.c:61`; used by the `console: uart` boards esp32s3-qemu and kincony-A16).
  - `usb_serial_jtag_vfs_use_driver` (`main/main.c:52`, `console: usb_jtag` boards).
  - The libc stdio init, which `fopen`s the console device (IDF `esp_libc/src/newlib_init.c:170`).
  - lwIP `sys_init` (above).
  - Both bench boards are `console: none` (`boards/m5stack-cardputer/board.yaml:13`, `boards/lilygo-t-embed-cc1101/board.yaml:43`).

**Invariants that must carry over:**
- Permissions are checked at call time before dispatch, through `duneos_supervisor_fs_permit` (`symbols.c:138-175`, `api.c:110-180`; ADR 046/047). Device names map through `fs_perm.c` `dev_node_perm()`, fail-closed for unmapped names, with console names mapped to UART (`fs_perm.c:55-95`, PERM-03).
- Safe points (ADR 060) and the SD I/O section (ADR 060 SHOTS-01 addendum, `duneos_supervisor_io_enter/leave`).
- The SD command-stream lock and the `sd/xfer` liveness section on every SD command (`vfs.c:277-331`).
- USB-04 MSC exclusivity, enforced below FatFS through the host probe (`vfs.c:310-321`).
- Runtime eject, remount and format of `/sd` (SETTINGS-05, SDTOOL-01) and the open-fd ledger (`sd_admin.c`, `vfs.c:349-352`).
- Boot order: USB pre-init first, then flash (fatal if absent), `/data`, `/sd` (optional), `/tmp`, `/dev`, then driver init, then MSC phase 2 and the CDC node (`vfs.c:895-953`, `vfs_dev.c:438-454`).
- The `main_task` stack budget on the boot path (`boards/lilygo-t-embed-cc1101/board.yaml:32` sets `main_task_stack: 5120`; the CardPuter's `board.yaml:18-30` records a measured 4276 B peak).

## Scope

This umbrella spec has six stages, S0 to S5. Each is a separate PR. Every stage keeps both boards booting, and is gated by its own acceptance criteria and board run.

- **S0 — Decision and pure core (dead but compiled).**
  - ADR 062 records the design decisions below.
  - Pure, host-tested modules: the mount table (longest-prefix match, runtime mount and unmount), the global fd table, and the wait-queue core for select/poll on OSAL primitives (`osal_sem`/`osal_mutex`/`osal_critical`, ADR 050). No caller yet.
- **S1 — One dispatch point.**
  - The libc syscall entry points and the exported fd/path symbols (`symbols.c` table and `api.c` `.fs` table) dispatch through `duneos_vfs`. `duneos_vfs` owns the single fd table.
  - Every existing filesystem still sits behind an esp_vfs passthrough backend. Behaviour is unchanged.
- **S2 — `/dev` and `/tmp` native.**
  - devfs and tmpfs become native backends. Their `esp_vfs_register` calls go away (`vfs_dev.c:415-432`, `vfs_tmp.c:384-403`).
  - select/poll on devfs fds wait on the native wait queues instead of `esp_vfs_select`.
  - ADR 060 owner-reaping and stop-wake semantics are preserved and extended to every waiter.
- **S3 — Sockets as native fds (P7).**
  - `socket`/`accept` return fds from the native table. Socket I/O goes to `lwip_*` from one allow-listed bridge file (NET-LWIP-01 P2).
  - One `select()`/`poll()` call waits on devfs fds and sockets together, read and write readiness included.
  - lwIP's own esp_vfs registration is neutralised (Q3).
- **S4 — Filesystems native.**
  - The LittleFS root and `/data` run on the LittleFS core with a flash block device. FAT `/sd` runs on the FatFS core (`ff.c` + `diskio_sdmmc`) without `vfs_fat.c`.
  - `sd_transaction_guarded`, eject, remount, format, the ledger, MTP and MSC behaviour are unchanged.
- **S5 — Purge and measure.**
  - No `esp_vfs.h`/`esp_vfs_fat.h`/`esp_littlefs.h` include remains under `kernel/` outside the console passthrough file (Q4).
  - `CONFIG_VFS_MAX_COUNT` is set to the measured residual need.
  - `duneos_esp_err_to_errno` (`vfs_errno.h`) is gone from the VFS files.
  - Port inventory, docs, ROADMAP and `CLAUDE.md` are updated, including the VFS-slot lesson.

**Design decisions this spec fixes (defaults of Q1-Q6 applied):**
- The fd space stays **global**: 0..63, lowest free fd first, as today. fds 0-2 keep their current meaning.
- `duneos_vfs` owns one table. Backend-local handles hide behind it.
- Mounts: `/` (root, matched when nothing longer matches), `/data`, `/sd`, `/tmp` and `/dev`, plus the ESP-IDF console paths, which reach esp_vfs through one passthrough backend.
- `DIR *` and `struct dirent` keep the libc layout apps see today (`api.h:79-81` hands them to apps as `void *`).

## Acceptance criteria

**Board run set R** (CardPuter `cardputer-full` and T-Embed `t-embed-full`, over `usb_shell`). Each stage lists the runs it needs. A run passes only if klog shows no Backtrace, no liveness reset and no watchdog.

- **R1 — Boot.** A cold boot reaches the launcher. The `VFS ready` line lists the same mounts as on `main` (`vfs.c:950-952`). `/board.info` exists. `free` shows the internal free heap, recorded next to the `main` baseline.
- **R2 — Files.**
  - `ls /`, `ls /bin`, `ls /sd`, `ls /dev`, `ls /tmp` and `cat /board.info`.
  - `echo a > /tmp/t; cat /tmp/t`, then `echo b > /sd/vfs_t; cat /sd/vfs_t; rm /sd/vfs_t`.
  - A 3-stage streaming pipeline (`ls /bin | grep a | wc`).
  - `df` on `/`, `/data` and `/sd` gives the same totals as on `main`.
- **R3 — poll and select on `/dev`** (the N4 run, `ROADMAP.md:2105`). `run poll_smoke`: the three 5 s windows return 0 when idle and 1 with `POLLIN` on a key or dial notch. `run -b poll_smoke`, then `kill poll_smoke` while it is blocked: klog says `stopped at a safe point`, with no forced stop.
- **R4 — Kills (TWDT-01).** The TWDT-01 repro three times in one boot, then 10 run/kill cycles of `launcher`/`settings`/`wifiscan`. No reset, no forced stop, and no `select: no free entry` line.
- **R5 — Network.**
  - `wifi_daemon` comes up. On the T-Embed it associates. On the CardPuter, until the owner supplies credentials, it reaches radio up plus `iw` scan (the N3 standard).
  - `run tcp_client` exchanges data where association is possible.
  - `kill tcp_client` while it is blocked in `select()` on a socket only: klog says `stopped at a safe point`.
- **R6 — SD lifecycle.**
  - `sd eject`, `ls /sd` (empty or ENOENT), `sd remount`, then `ls /sd` again.
  - MTP: a PC lists `/sd` and copies one file both ways.
  - T-Embed in `usb.msc` mode: while the host owns the medium, a device-side `cat /sd/x` fails with EIO. After unplug, it succeeds.
- **R7 — Persistence.** A `/data` file and the wifi `known.yaml` written under `main` are still readable after flashing only the new kernel (no sysbin or userdata reflash). The flash root image built by `dbt system flash` mounts without being reformatted.
- **R8 — Size.** `python3 tools/dbt.py system size` passes `boards/<board>/ram_budget.yaml` for both profiles. The boot free heap from R1 is no more than Q5's budget below the `main` baseline.

**S0**

- [ ] AC1 — `docs/adr/062-native-vfs.md` exists in Nygard format and records:
  - the global fd space and its bounds;
  - the mount table and longest-prefix rule, root included;
  - the backend contract;
  - the wait-queue model on OSAL;
  - socket ownership (P7);
  - the exhaustive list of esp_vfs residues and why each stays;
  - the stage plan.

  `docs/adr/README.md` indexes it. Verify by reading the files.
- [ ] AC2 — `tests/host/test_vfs_mount.c` passes under `make -C tests/host test`. It asserts the match for each of these paths:

  | Path | Resolves to | Remainder |
  | --- | --- | --- |
  | `/sd/a/b` | `/sd` | `/a/b` |
  | `/sdx` | root | — |
  | `/` | root | — |
  | `/dev/input/event0` | `/dev` | — |
  | `/tmp` | `/tmp` | `/` |
  | `/data/x` while `/data` is unmounted | root | — |

  It also asserts that a runtime unmount and remount of `/sd` leaves `/`, `/tmp` and `/dev` resolvable throughout, and that `duneos_vfs_mounts_list()` returns the live mounts in mount order.
- [ ] AC3 — `tests/host/test_vfs_fdtable.c` passes. It asserts:
  - a new fd is the lowest free one;
  - the 65th concurrent open fails with `EMFILE`;
  - `close`/`read` on a closed or out-of-range fd fail with `EBADF`;
  - `F_DUPFD` with a minimum returns the lowest free fd at or above it;
  - after `dup2(a, b)`, a close of `a` leaves `b` usable until its own close, and the backend sees one close per handle.
- [ ] AC4 — `tests/host/test_vfs_wait.c` passes against the OSAL pthread backend (`osal_pthread.c`). It asserts:
  - a waiter on N fds returns when one becomes readable from task context;
  - the same from the ISR-notify path;
  - it returns with 0 after its timeout, never earlier;
  - it returns when its task is stop-woken, whatever fd kinds it waits on;
  - an entry reaped for a deleted task is never notified afterwards;
  - a wait allocates nothing from the heap (malloc counter unchanged across 1000 waits).
- [ ] AC5 — The S0 modules contain no `esp_*`, `freertos/` or `lwip/` include. Verify with `grep -L` on the new `.c`/`.h` files. `tests/host/Makefile` builds each test above, so `python3 tools/dbt.py test` runs them.

**S1**

- [ ] AC6 — The kernel ELF built in `build-<board>/` for `m5stack-cardputer` and `lilygo-t-embed-cc1101` resolves the libc entry points to `duneos_vfs` code, either directly or through linker `--wrap`: `_open_r`, `_close_r`, `_read_r`, `_write_r`, `_lseek_r`, `_fstat_r`, `_fcntl_r`, `_stat_r`, `_unlink_r`, `_rename_r`, `_mkdir_r`, `_rmdir_r`, and `opendir`/`readdir`/`closedir`/`ioctl`/`select`/`poll`. Verify with `xtensa-esp32s3-elf-nm`/`objdump` on that ELF, transcript pasted in the PR. Not a pytest (LEG-38: the ELF is gitignored).
- [ ] AC7 — The `symbols.c` exports `lseek`, `fstat`, `fcntl`, `ioctl`, `readdir`, `mkdir`, `rmdir`, `unlink`, `rename` (`symbols.c:340-363`) and the `api.c` `.fs` members (`api.c:342-361`) reach the same dispatch as `open`/`read`/`write`. A new `tools/dbt/tests/test_vfs_single_dispatch.py`, reading the git index, fails if any of these rows names a libc function directly.
- [ ] AC8 — Unchanged and passing: `tests/host/test_fs_perm.c`, `test_dev_select.c`, `test_poll_shim.c`, `test_sd_admin.c`, `test_msc_guard.c`, `test_tmpfs_*`, `tools/dbt/tests/test_devfs_rows.py`, `test_select_error_no_spin.py`, `test_sd_admin_source.py`. Call-time permission checks still run before dispatch: `duneos_supervisor_fs_permit` is called ahead of any backend in `duneos_open`, `duneos_stat` and `duneos_opendir` and their `api.c` twins (code read plus `test_fs_perm`).
- [ ] AC9 — A write issued before `duneos_vfs_init()` does not fault: ESP-IDF startup logs and `klog` writes. On the board, the first 20 klog lines of a cold boot match `main`'s, apart from timestamps and heap figures.
- [ ] AC10 — `python3 tools/dbt.py test --qemu` passes. ADR 039 bench: loader, VFS and boot sequence.
- [x] AC11 — Board run R1, R2, R3, R4, R6 on both boards. Passed 2026-12-17 (main after #210, both boards): R1 boot (`VFS ready` with `/data /sd /tmp /dev`; boot stack peak CardPuter 4436/5632 B, T-Embed 4440/5632 B; internal free CardPuter 134748 B, T-Embed 233891 B), R2 files (`ls`, `/tmp` and `/sd` write/read/rm, 3-stage pipeline, `df`), R3 `poll_smoke` killed while blocked stops cleanly, R4 10 kill/relaunch cycles of launcher/settings/wifiscan, R6 `sd` eject/remount and an MTP 300 KB round trip with an identical md5. 0 alerts in klog.

**S2**

- [~] AC12 — `vfs_dev.c` and `vfs_tmp.c` include no `esp_vfs.h`, and no `esp_vfs_select_*` symbol remains in the kernel ELF (`nm`). `tests/host/stubs/esp_vfs.h` is no longer needed by `test_tmpfs_readdir`. S2 state: the two files reference no `esp_vfs*` symbol (`nm` of their objects, `tools/dbt/tests/test_vfs_single_dispatch.py`) and `test_tmpfs_readdir` no longer builds against the stub. The ELF still carries `esp_vfs_select`, `esp_vfs_select_triggered` and `_triggered_isr` on both bench boards: ESP-IDF's console VFS drivers (`uart_vfs.c`, `usb_serial_jtag_vfs.c`) and `vfs_eventfd.c` reference the last two, and the passthrough's `select` reaches the first for the socket and file paths that stay on `esp_vfs` until S3. The console part is the residue of ADR 062 decision 9, so the `nm` clause cannot close completely before S5.
- [x] AC13 — `duneos_dev_select_wake_task` (successor: `duneos_vfs_task_wake`, `vfs_posix.h`) wakes a task waiting in `select`/`poll` on any fd set. `test_vfs_wait.c`, `test_vfs_dispatch.c` and `test_vfs_devfs.c` cover this. ADR 060 gets an addendum saying the forced-delete leak of `esp_vfs_select` allocations (ADR 060:26) no longer exists.
- [ ] AC14 — `/dev/ttyUSB0` (`drv_usb_cdc.c:211-222`), `/dev/shellpipe`, `/dev/input/event0`, `/dev/gpiochip0`, `/dev/fb0` (T-Embed) and `/dev/dsp` open, read and write as on `main`. Shown by R2, R3 and the launcher, `files`, `tone` and `snake` running interactively on both boards.
- [ ] AC15 — Board run R1-R4 and R6 on both boards.

**S3**

- [x] AC16 — No file under `kernel/` references `vfs_lwip`, `esp_vfs_lwip_sockets_register` or `esp_vfs_register_fd_range` outside comments. A `tools/dbt/tests` test reading the git index enforces this; it is the NET-LWIP-01 AC3 test if that test exists by then. Only the one socket bridge file includes `lwip/` headers. Delivered: `tools/dbt/tests/test_lwip_confinement.py` (the NET-LWIP-01 AC3 test); the registration is neutralised from `arch/` (`hal_lwip_glue.c`), the kernel only forwards the names the arch lists.
- [~] AC17 — `socket()` and `accept()` return fds from the native table, below `FD_SETSIZE`, tracked in the slot's `fd_mask`. On the board, an app that opens 3 sockets and leaves them open is reclaimed when killed: a second identical run is not refused with `EMFILE`/`ENFILE` (10 consecutive runs of `tcp_client` killed mid-connection).
- [~] AC18 — One `select()`/`poll()` call wakes on whichever comes first: a devfs fd (key press) or a socket (incoming data). It reports `POLLOUT`/writefds for a connected non-blocking socket. Host: `test_vfs_wait.c` with a fake socket backend. Board: R5.
- [~] AC19 — `CONFIG_VFS_MAX_COUNT` is no longer needed for lwIP. With WiFi up on both boards, no `esp_vfs` registration fails. Board: R5 shows no `ESP_ERR_NO_MEM` from VFS in klog.
- [~] AC20 — Board run R1, R3, R4, R5 on both boards. S3 state: host and build gates done (`test_vfs_socket`, the four pytest files, the kernel build on the four boards); the runs, AC17 and AC19 are listed in `ROADMAP.md` §6.

**S4**

- [x] AC21 — `vfs.c` (or its successors under `kernel/duneos_kernel/src/vfs/`) calls neither `esp_vfs_littlefs_register` nor any `esp_vfs_fat_*` function, and `drv_usb_mtp.c` does not call `esp_vfs_fat_info`. Verify with `grep`.
- [ ] AC22 — The native LittleFS backend reads images written by `tools/dbt/flashimg.py` with block 4096, read 256, prog 256 (`flashimg.py:37-39`) and the existing `/data` partition, without reformatting. `format_if_mount_failed` semantics stay: an unreadable root is formatted, an absent partition is a fatal boot error with the same klog line as `vfs.c:162-172`. Board: R7.
- [ ] AC23 — Every SD command still goes through the guarded transaction, which takes the bus lock, refuses when the host owns the medium and enters the `sd/xfer` liveness section (`vfs.c:310-331`). `sd format` on a test card, `sd eject` and `sd remount` behave as on `main`. Board: R6. A host test covers the mount, unmount and format sequencing of the backend with a fake disk.
- [ ] AC24 — The USB MSC storage stays in `MOUNT_USB` mode and registers no FAT mount on `/sd` (`CLAUDE.md` USB-04 lesson). Verify: `grep -n MOUNT_APP kernel/` finds nothing; R6 MSC step passes on the T-Embed.
- [ ] AC25 — Board run R1, R2, R6, R7, R8 on both boards.

**S5 and whole-phase**

- [x] AC26 — Under `kernel/`, `esp_vfs.h`, `esp_vfs_fat.h` and `esp_littlefs.h` appear only in the console passthrough file(s) named in ADR 062. `kernel/duneos_kernel/CMakeLists.txt` REQUIRES and `idf_component.yml` match what is still used: `joltwallet/littlefs` is gone, or justified in ADR 062.
- [x] AC27 — `DUNEOS_ABI_VERSION` stays 8 if no exported symbol, `duneos_api_t` member or struct layout changed (`fd_set`, `struct stat`, `struct dirent`, `struct pollfd`). A `_Static_assert` block in one kernel translation unit pins `sizeof`/`offsetof` of `struct dirent.d_name`, `struct stat` and `fd_set` to their current values. If any stage changes one of them, that stage bumps `abi.h` with a history line, per the `abi.h:8-13` rules.
- [~] AC28 — Delivered on host and build gates, board runs R1-R8 pending (`ROADMAP.md` §6). `project/port-inventory.md` rows for `vfs.c`, `vfs_dev.c`, `vfs_tmp.c`, `vfs_poll.c` and `symbols.c` (`port-inventory.md:66-70`) describe the new state, and `python3 tools/dbt.py port-inventory --check` passes. `ROADMAP.md:1852-1853` are ticked `[~]` until R1-R8 pass on both boards, then `[x]`. The `CLAUDE.md` VFS-slot lesson and the "Phase 27 — Not started" row are corrected everywhere they appear (`grep` for `VFS_MAX_COUNT` and `esp_vfs` in `CLAUDE.md`, `docs/`). `docs/dev/architecture.md` and `docs/dev/posix-conformance.md` describe the native VFS.
- [x] AC29 — `python3 tools/dbt.py flash kernel --build-only` passes with no new warning for `m5stack-cardputer`, `lilygo-t-embed-cc1101`, `esp32s3-qemu` and `kincony-A16`. `python3 tools/dbt.py buildall` passes. `python3 tools/dbt.py test` passes. All after every stage.

## Out of scope

- Per-task or per-process fd tables, and `dup2` onto fd 0 per process (Q1). The global table stays.
- Changing the app ABI: `fd_set`/`FD_SETSIZE`, `struct stat`, `struct dirent`, `pollfd`, export names, `duneos_api_t`. The only exception is a stage that must, under AC27.
- The lwIP vendoring decision itself (NET-LWIP-01), `hal_net.h`, `netif.h`, the WiFi driver rewrite (N3 and beyond) and Ethernet (P6).
- Delivering the USB-04 Q3 `-EBUSY` on app-facing `/sd` calls, and sections around `/sd` path operations (SHOTS-01 follow-up). The native dispatch must leave a single place where both can be added (Q6).
- Route A, SD-only boot (Phase 25.10). The flash-first, fatal-if-absent invariant is unchanged.
- bspgen-generated files (`sdkconfig.board`, `board_config.h`, `partitions.csv`, `idf_target.txt`), and the partition layout.
- The `vfs.c` SD bus migration to `hal_spi.h`/`hal_gpio.h` (`ROADMAP.md` Phase 27 DHI bullet). That is a separate item, but it can ride with S4 if trivial.
- App-side libc (OSAL-03). It reaches the kernel only through the API table.

## Risks

- **LEG-37 boot-path stack.**
  - S1 puts a dispatch layer under every libc call made by `main_task` during `duneos_vfs_init()`, `write_board_info()`, init.yaml parsing and the first loads. The path that overflowed (`lfs_bd_crc`) is the LittleFS one that S4 rewrites.
  - The T-Embed's `main_task` is 5120 B (`boards/lilygo-t-embed-cc1101/board.yaml:32`). The CardPuter's recorded peak is 4276 B (`boards/m5stack-cardputer/board.yaml:18-30`).
  - Every stage needs its R1 board run, with `CONFIG_FREERTOS_WATCHPOINT_END_OF_STACK` armed, before merge. The stage PR should record `uxTaskGetStackHighWaterMark` after service launch.
- **Writes before init.** ESP-IDF startup and `klog` write through libc before `duneos_vfs_init()` (`newlib_init.c:170`, `main.c`). A dispatch that faults on an uninitialised table is a dead boot with no log. That is why AC9 exists.
- **Two fd spaces during the transition.** In S1-S3, esp_vfs still allocates its own fds for the passthrough backend. If native fds and esp_vfs fds can collide or diverge, captured stdout (`captured_stdout.c`), the shells' fd guard and `fd_mask` reclaim break silently. ADR 062 must state how passthrough handles are kept private.
- **lwIP registers itself anyway.**
  - IDF `sys_init()` calls `esp_vfs_lwip_sockets_register()` with `ESP_ERROR_CHECK` (`sys_arch.c:419`, `vfs_lwip.c:137`). That holds whatever DuneOS does.
  - If it is left alone, a slot is still consumed and the lazy-abort lesson survives. If it is wrapped away, any ESP-IDF component that does `read`/`write` on a socket fd through libc breaks (DuneOS uses none that I found; to be confirmed in S3).
- **Combined device+socket wait.** lwIP's select/poll waits on its own per-thread semaphore. Bridging it with devfs wait queues without a polling loop is the hard part of S3. A polling fallback would bring back the TWDT-01 starvation class.
- **On-disk compatibility.** A LittleFS core or configuration that differs from the joltwallet component (disk version, `name_max`, attributes) could reformat `/data` (wifi credentials, scores) or the root on first boot. A FatFS configuration change (LFN heap, `FATFS_MAX_LFN 255`, `sdkconfig.defaults:37-38`) could change names seen through MTP.
- **USB MSC exclusive mode.**
  - The guarantee sits below FatFS: the host probe in `sd_transaction_guarded`, and the `--wrap`ped MSC sector callbacks in `drv_usb_msc_io.c`.
  - If the S4 FAT backend opens its own path to the card, or mounts FAT a second time, the host and the device race the FAT cache.
  - `drv_usb_register()` must still run after the `/sd` mount and the driver init (`vfs_dev.c:444-448`).
- **Liveness and forced stops.**
  - A backend operation that blocks without a bounded section turns a stuck card into a hang the task watchdog cannot see (BRICK-01).
  - A forced delete inside a native backend must leave no VFS lock held. Fd-table and mount-table locks must never be held across a backend call that can block on hardware.
- **RAM on the CardPuter (about 25 KB free with WiFi up, ADR 060 SHOTS-01 addendum).**
  - During S1-S3 both esp_vfs and the native tables exist. The saving only arrives at S4/S5. R8 is checked at every stage, not only at the end.
  - A heap allocation per open or per wait is a fragmentation regression (ADR 008).
  - No IRAM ISR may call the heap (RAM-02). The ISR notify path must not allocate.
- **PSRAM vs no-PSRAM.** The T-Embed (PSRAM) can hide an allocation that fails on the CardPuter. Both boards run every stage.
- **Generated-file drift.** `CONFIG_VFS_MAX_COUNT` lives in `sdkconfig.defaults`, which is not generated, so lowering it is allowed. The KCONFIG defaults policy (`setup.build_idf_env`) makes the new value apply without a clean.

## Open questions

- Q1 — Fd space: (a) keep the single global table, 0..63, lowest free first; (b) one table per slot, with pthreads sharing their creator's; (c) global numbering with per-slot ownership checks (a task may only use fds its slot opened).
  Default: (a). It is what ADR 059 and `captured_stdout.c` are built on, it changes no app contract, and it keeps this rewrite ABI-neutral. (b) and (c) are a later spec once the native table exists.
- Q2 — LittleFS core for S4: (a) the `third_party/littlefs` submodule (pure C, unused today) with a DuneOS flash block device; (b) the core shipped inside the joltwallet component, without its esp_vfs adapter.
  Default: (a). It removes the duplicate copy the CMake comment flags (`CMakeLists.txt:89`), keeps the port free of an IDF managed component, and AC22 pins image compatibility. The flash block device needs a HAL seam (`hal_flash.h`, Xtensa backend over `esp_partition`) in the same stage.
- Q3 — lwIP's own esp_vfs registration once sockets are native: (a) `--wrap=esp_vfs_lwip_sockets_register` to a no-op, as the USB-04 `--wrap` precedent does; (b) leave it registered and unused; (c) defer S3 until NET-LWIP-01 is decided.
  Default: (a), done in S3. P7 asks the native VFS to own socket fds; (b) keeps the slot and the abort path the CLAUDE.md lesson warns about. S3 waits for NET-LWIP-01 to be accepted; S0-S2 and S4 do not.
- Q4 — What may still need esp_vfs after S5: (a) nothing on `console: none` boards, with one passthrough backend for `uart_vfs`/`usb_serial_jtag_vfs`/libc stdio on `console: uart|usb_jtag` boards (esp32s3-qemu, kincony-A16, recovery `jtag_shell`); (b) replace those IDF console VFS drivers with DuneOS devfs drivers too.
  Default: (a). The console drivers are IDF code tied to IDF stdio. (b) belongs to Phase 28.5 (entry-point decoupling), which already owns the console split.
- Q5 — RAM budget for the whole phase on the CardPuter: (a) boot free internal heap at S5 is no lower than `main`'s, and no intermediate stage costs more than 2 KiB below it; (b) only S5 is judged.
  Default: (a). Two intermediate PRs reach `main` with both tables alive, and the CardPuter's WiFi headroom is already thin (RAM-02, MEM-01). The 2 KiB figure is a proposal for the owner to confirm, not a measurement.
- Q6 — Should the native dispatch also deliver the two `/sd` items it makes cheap: the USB-04 Q3 `-EBUSY` for app calls while the host owns the medium, and SHOTS-01 I/O sections around `unlink`/`rename`/`mkdir`/`rmdir`/`readdir`/`stat` on `/sd`? (a) no, keep them as separate follow-ups; (b) yes, in S4.
  Default: (a). Each changes behaviour the board runs would then have to separate from the rewrite. The spec only requires the dispatch to offer one place to add them.
- Q7 — Spec granularity: (a) this umbrella spec, one PR per stage, each PR gated by its stage's ACs and board runs; (b) one spec per stage (SPEC-vfs-native-01..06).
  Default: (a). The decisions (ADR 062) and the board run set are shared. A stage that finds itself needing an ABI bump or a new decision stops, and that point gets its own spec.
