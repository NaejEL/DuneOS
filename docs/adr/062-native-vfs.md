# ADR 062 — A native VFS replaces `esp_vfs`: one fd table, one mount table, one wait model

**Status:** Proposed · 2026-12-17 — accepted once the owner approves `specs/SPEC-vfs-native-01.md` and the board runs of its stages are recorded.

## Context

Every kernel `open()`, every app `read()` and every `select()` goes through ESP-IDF's `esp_vfs` today:

- libc's `_open_r` family is a weak alias in `esp_libc`; the `vfs` component defines it. Kernel-internal file calls (MTP, shot, loader, init) reach `esp_vfs` through it, and so do the exported `lseek`, `fstat`, `fcntl`, `ioctl`, `readdir`, `mkdir`, `rmdir`.
- `esp_vfs` owns the fd table (`FD_SETSIZE` = 64 entries, shared by every task) and a mount table of `CONFIG_VFS_MAX_COUNT` slots. Each backend keeps a second fd table behind it (devfs 32, tmpfs 16).
- `select()` on a device uses the `esp_vfs` start/end bridge. Only read readiness exists, and ADR 060 records that a task deleted inside it still leaks `esp_vfs`'s own allocations.
- lwIP registers its socket fd range with `esp_vfs` on first use and aborts when no slot is left. That is how the slot count became a boot-time hazard.
- Both file systems sit behind `esp_vfs` adapters (`esp_vfs_littlefs_register`, `esp_vfs_fat_*`), and the `third_party/littlefs` submodule is compiled nowhere.

A port to another chip is only worth doing on finished abstractions (owner's decision, 2026-12-17). The VFS is the last kernel layer still written against ESP-IDF's own. The rewrite is staged (S0 to S5, `specs/SPEC-vfs-native-01.md`). This ADR fixes the design the stages share, so each stage's PR is judged against one text.

## Decision

1. **One global fd space, 0 to 63, lowest free fd first.** It is the table apps already see: `FD_SETSIZE` is frozen at 64 in the app ABI (`socket.h`), and ADR 059 and captured stdout rely on the table being shared by every task. The 65th concurrent open fails with `EMFILE`. A bad or closed fd is `EBADF`. `F_DUPFD` takes the lowest free fd at or above its minimum. `dup2` makes two fds name one open file; the backend sees one close, when the last of them closes. fds 0 to 2 keep their meaning. A per-task or per-slot table is a later decision, once this one exists.
2. **The fd table owns the numbers; backends own handles.** A backend's own descriptor, whatever its range, is private to the table entry. While `esp_vfs` is still behind a passthrough backend (S1 to S3), its fds are handles in that space and never reach an app. The table holds a short critical section only, and never holds it across a backend call.
3. **A mount table with longest-prefix match, root included.** The root (`/`) matches what nothing longer claims. A mount matches on a path component boundary: `/sdx` is a root path, `/sd/a` is an `/sd` path, `/tmp` resolves to `/tmp` with the remainder `/`. Mounts and unmounts happen at run time (SD eject and remount); a point that is not mounted falls through to the root; the live mounts list in mount order (`ls /`). Fixed size (8), no heap.
4. **The backend contract.** A backend is a const table of operations with a context pointer: `open`, `close`, `read`, `write`, `lseek`, `fstat`, `ioctl`, a readiness query, and the path operations (`stat`, `unlink`, `rename`, `mkdir`, `rmdir`, `opendir`/`readdir`/`closedir`). Each returns 0 or a count on success and `-errno` on failure (ADR 001); the libc boundary alone turns that into `errno`. The permission check (ADR 046, 047) runs in the dispatch layer before any backend, never inside one. A backend operation that can block on hardware does so inside a bounded liveness section (BRICK-01). `DIR *` and `struct dirent` keep the libc layout apps see today. S0 declares only the `close` member the fd table calls; each later stage adds the members its first caller needs.
5. **Wait queues on OSAL.** `select()` and `poll()` share one waiter table. A waiter holds the fds it watches, per kind (read, write, except), and one binary semaphore made once at init. A wait is begin (register), the caller's own readiness check of every fd, block, end. Registering before the check means a notify between the check and the block is not lost. A backend raises readiness with `notify` from a task or `notify_isr` from an interrupt; both record the bits under a short critical section and give the semaphore after leaving it. Nothing is allocated per wait, and no IRAM ISR touches the heap (RAM-02). A timeout is never early. A stop request wakes every wait its task is in and the wait returns `-EINTR` (ADR 060). The supervisor reaps a deleted task's waiters, so a freed waiter is never notified again and a forced delete leaks nothing: the leak ADR 060 records for `esp_vfs_select` goes away with it. The table holds 8 waiters (the devfs bridge held 4).
6. **Sockets are native fds (P7).** `socket` and `accept` take an fd from the native table; the backend handle is the lwIP socket. One bridge file calls `lwip_*` and is the only file under `kernel/` that includes `lwip/`. Its readiness reaches the same wait queues, so one `select()` or `poll()` waits on a device and a socket together. A polling fallback is refused: it brings back the TWDT-01 starvation. lwIP's own registration with `esp_vfs` is wrapped to a no-op at link time, as `drv_usb_msc_io.c` wraps the MSC callbacks. Which lwIP, and how its event callback feeds the queues, is NET-LWIP-01's decision and S3's review.
7. **File systems native, last.** S4 runs LittleFS from the `third_party/littlefs` core over a flash block device behind a small HAL seam, and FatFS from its core over the SD driver, with no `vfs_fat.c`. The on-disk formats do not change (block 4096, read and program 256). The guarded SD transaction, eject, remount, format, the open-fd ledger and the MSC exclusivity guarantee below FatFS are unchanged. The MSC storage stays in USB mode and never mounts FAT a second time.
8. **No ABI change by design.** Exported names, `fd_set`, `struct stat`, `struct dirent` and `struct pollfd` keep their layout. A stage that must change one bumps `DUNEOS_ABI_VERSION` and says so.
9. **The residues of `esp_vfs`, and why each stays.**
   - *The console passthrough backend*: `uart_vfs_dev_use_driver` (`console: uart` boards), `usb_serial_jtag_vfs_use_driver` (`console: usb_jtag` boards) and libc's stdio init are ESP-IDF code tied to ESP-IDF's stdio. Both bench boards are `console: none` and register none of it. Replacing them belongs to the entry-point split (Phase 28.5). Only this one file may include `esp_vfs.h` after S5.
   - *Until S2*: devfs and tmpfs register with `esp_vfs`; *until S4*: the two file systems do, through their adapters. These are the stages' work, not residues.
   - *lwIP's `esp_vfs_lwip_sockets_register`*: called by lwIP's own `sys_init`, so it cannot be removed, only neutralised (decision 6).
   After S5, `CONFIG_VFS_MAX_COUNT` is set to the measured need of the console passthrough, and the lesson in `CLAUDE.md` about VFS slots is rewritten.

## Staging

| Stage | Content | Board run before merge |
| --- | --- | --- |
| S0 | This ADR; the mount table, the fd table and the wait-queue core as pure, host-tested modules, compiled into the kernel with no caller | none (nothing runs) |
| S1 | One dispatch point: libc syscalls and the exported fd and path symbols go through the native table; every file system still behind an `esp_vfs` passthrough | boot, files, poll, kills, SD lifecycle |
| S2 | devfs and tmpfs native; select and poll on the native queues | boot, files, poll, kills, SD lifecycle |
| S3 | Sockets as native fds; one combined wait; lwIP registration neutralised | boot, poll, kills, network |
| S4 | LittleFS and FatFS native | boot, files, SD lifecycle, persistence, size |
| S5 | Purge, `CONFIG_VFS_MAX_COUNT` from measurement, docs | size |

Each stage is its own PR. It reaches `main` only after its board run, because it changes what both boards link on the boot path and the stack depth under every libc call (LEG-37). A stage that needs a new decision or an ABI bump stops, and that point gets its own spec.

## Consequences

- S0 changes nothing at run time: the three modules are linked in and unused, and the linker drops them. The boards' behaviour, sizes and ABI are those of `main`.
- During S1 to S3 two tables exist, so RAM is checked at every stage: no intermediate stage may cost the CardPuter more than 2 KiB of boot free heap against `main` (a proposal for the owner to confirm), and S5 may cost none.
- The host tests of the three modules run on the pthread OSAL backend. Its `_from_isr` calls degrade to the task calls, so the ISR path is tested for its logic, not for its context.
- One place now exists to add what ADR 060's SHOTS-01 addendum and USB-04 left open (an I/O section or `-EBUSY` around `/sd` path operations). They are not part of this rewrite, so the board runs can tell a regression from a feature.

## Alternatives considered

- **Keep `esp_vfs` and only replace `select`.** It leaves the slot-count hazard, the double fd tables and the `esp_vfs_lwip` abort, and the port would still carry ESP-IDF's VFS.
- **Per-slot fd tables now.** It changes what a shell hands its children (ADR 059) and is not ABI-neutral. It is easier to add once the table is ours.
- **Take the LittleFS core from the joltwallet component.** It keeps an IDF managed component and the duplicate copy the kernel's CMake file already flags. The image compatibility is pinned by a stage criterion instead.
- **Replace the IDF console VFS drivers in this phase.** They are tied to ESP-IDF's stdio, which the entry-point split owns.
- **Big bang.** A single change to every libc call on the boot path cannot be bisected on a board, and LEG-37 says that is how a stack overflow hides.
