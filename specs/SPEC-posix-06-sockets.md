Status: APPROVED (owner, 2026-12-17: defaults)
Blocking questions: none
Files scope: kernel/duneos_kernel/src/vfs/vfs_socket.c, kernel/duneos_kernel/include/duneos/vfs_socket.h, kernel/duneos_kernel/src/symbols.c, kernel/duneos_kernel/src/supervisor.c, kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c, kernel/duneos_kernel/include/duneos/socket.h, kernel/duneos_kernel/include/duneos/abi.h, kernel/duneos_kernel/CMakeLists.txt, sdk/net/**, tools/dbt/builder.py, libdune/src/**, tests/host/**, tools/dbt/posix_profile.yaml, tools/dbt/posix_probe.json, tools/dbt/tests/**, apps/user/test_posix_sock/**, apps/user/sock_smoke/**, docs/dev/**, docs/adr/013-network-architecture.md, docs/adr/062-native-vfs.md, ROADMAP.md, CHANGELOG.md
Depends on: VFS-NATIVE-01 S3 (#220, sockets are native fds), NET-LWIP-01 option A (ADR 013 addendum 2026-12-17), OSAL-03 (#221, app libc and layout gate)
Delivered when: the `test_posix_sock` board run (AC12) passes on the CardPuter and the T-Embed. The DNS line of that run needs a WiFi association (N3's open item) and may be recorded separately.

# SPEC — POSIX-06: what remains of sockets after native fds

## Context

Measured on origin/main @ ebea5a5c (ABI 9).

- **What S3 delivered** (ADR 062 "Stage S3", `docs/adr/062-native-vfs.md:75-85`; ADR 013 addendum, `013-network-architecture.md:238-247`):
  - `socket()` and `accept()` return native fds (`vfs/vfs_socket.c:160-172`);
  - `read`/`write`/`close`/`fcntl`/`ioctl`/`fstat` on a socket go through the socket backend (`:131-140`);
  - readiness comes from lwIP's netconn callback (`:32-51`), so one `select()`/`poll()` waits on devices and sockets together (`062:82`);
  - a killed app's sockets are closed with its fds (`symbols.c:274-291`).
  
  The socket ABI is frozen against the compiled lwIP (`drivers/net/socket_abi_freeze.c`, `test_socket_abi_freeze.py`), which bumped the ABI to 9 for the `MSG_*` values (`abi.h:47-49`).
- **What the inventory says** (`docs/dev/posix-conformance.md:47, 771-790`). EXT-SOCKETS: 0 provided, 17 partial, 3 absent.
  - All 17 partial rows carry the same two reasons: "declared by <duneos/socket.h>, not <sys/socket.h|netdb.h|arpa/inet.h>", and "only on a board with CONFIG_DUNEOS_DRV_WIFI".
  - Absent: `inet_ntoa` ("not declared by <arpa/inet.h>", `:778`), `recvmsg` and `sendmsg` ("<sys/socket.h> is missing from the toolchain", `:784, 786`).
  - The toolchain's PicoLibc ships no `sys/socket.h`, `netinet/`, `arpa/`, `netdb.h` or `sys/uio.h` (checked in `esp-15.2.0_20251204/xtensa-esp-elf/picolibc/include`). The probe records `header_missing` for `recvmsg`/`sendmsg` (`tools/dbt/posix_probe.json`).
  - Profile: `tools/dbt/posix_profile.yaml:324-333`, with the `via: duneos/socket.h` list at `:342-345`.
- **Exports today.** Everything is `SYM_P(..., DUNEOS_PERM_NET)` under `#ifdef CONFIG_DUNEOS_DRV_WIFI` (`symbols.c:504-538`):
  - `socket`, `bind`, `listen`, `accept`, `connect`, `send`, `recv`, `sendto`, `recvfrom`, `setsockopt`, `getsockopt`, `shutdown` (`:520-531`);
  - `getaddrinfo`/`freeaddrinfo`, which are lwIP's own functions with no wrapper (`:532-533`);
  - `inet_addr`, the non-POSIX `inet_ntoa_r`, `inet_ntop`, `inet_pton` (`:534-537`).
  
  `select`, `poll` and `fcntl` are unconditional SYM rows (`:357, 360, 365`). `vfs_socket.c` and the freeze are compiled only with `CONFIG_DUNEOS_DRV_WIFI` (`kernel/duneos_kernel/CMakeLists.txt:245-252`). Every board that has a network declares `wifi:`, `kincony-A16` included.
- **Gaps against the requested list.**

  | Interface | State today | Evidence |
  | --- | --- | --- |
  | `getsockname`, `getpeername` | not exported, not declared, not in the profile; lwIP has them | `symbols.c:504-538`; ESP-IDF `lwip/src/api/sockets.c:2829, 2835` |
  | `recvmsg`, `sendmsg` | absent; lwIP has them; `struct msghdr`/`iovec` not in `duneos/socket.h` | `posix-conformance.md:784, 786`; `sockets.c:1326, 1467` |
  | `gai_strerror`, `EAI_*` | absent; `duneos/socket.h` defines `struct addrinfo` and `AI_*` only; lwIP returns `EAI_NONAME` 200 … `NO_DATA` 211, so `tcp_client` can only print the raw number | `socket.h:157-171`; ESP-IDF `lwip/netdb.h:68-75`; `apps/user/tcp_client/tcp_client.c:47-49` |
  | `inet_ntoa` | absent; only `inet_ntoa_r` is exported | `socket.h:241`, `symbols.c:535` |
  | `htons`/`htonl`/`ntohs`/`ntohl` | macros in `duneos/socket.h`, not in the profile | `socket.h:205-208` |
  | `fcntl(F_SETFL, O_NONBLOCK)` on a socket | works: dispatch → `sk_fcntl` → `lwip_fcntl`; lwIP takes the libc's `O_NONBLOCK` because `lwipopts.h:15` includes `<sys/fcntl.h>` before its own fallback (`lwip/sockets.h:452-453`). Only `O_NONBLOCK` is accepted by `F_SETFL`; `F_GETFD`/`F_SETFD` are `ENOSYS`. Not covered by the freeze | `vfs_dispatch.h:97-110`, `vfs_socket.c:97-102`, ESP-IDF `sockets.c:3965-3976`; no `O_NONBLOCK` in `socket_abi_freeze.c` |
  | `ioctl(FIONREAD/FIONBIO)` | reaches `lwip_ioctl`, but neither constant is in `duneos/socket.h` | `vfs_socket.c:104-109`; ESP-IDF `lwip/sockets.h:403-424` |
  | `poll`/`select` over sockets | native, mixed sets included; `select` stays partial only for console passthrough fds (S5) | `062:82`; `posix-conformance.md:248` |

- **Behaviour gaps.**
  - Blocking `recv`, `accept` and `connect` "block inside lwIP on its own semaphore … a stop request ends them at the next wrapper safe point, not inside lwIP" (`062:84`). An app blocked there is stopped by force after `DUNEOS_STOP_GRACE_MS` (ADR 060 decision 3).
  - `read()` validates its destination (`symbols.c:303-305`). `recv`/`recvfrom` pass the app's pointer to lwIP unchecked (`vfs_socket.c:198-216`).
  - `getaddrinfo` results come from the kernel heap: `MEMP_MEM_MALLOC 1` (ESP-IDF `lwipopts.h:105`) turns `memp_malloc(MEMP_NETDB)` (`netdb.c:346`) into `mem_malloc`. They are not tracked per app, so a killed app leaks them.
  - lwIP starts only inside `duneos_wifi_init` (`drv_wifi.c:94-101`). The socket bridge has no guard for "lwIP not started" (`vfs_socket.c:160-164`). What `socket()` does on a boot where WiFi was never initialised is **unmeasured**.
- **DNS today.**
  - The resolver is lwIP's.
  - Only IPv4: `CONFIG_LWIP_IPV6=n` (`sdkconfig.defaults:106`), asserted by `socket_abi_freeze.c:27`.
  - Only numeric services (`netdb.c:457`, "only ASCII integers (port numbers) are supported").
  - No hosts or services file.
  - The servers come from lwIP's DHCP client: no file under `kernel/` or `arch/` sets a DNS server.
  - A lookup blocks the calling task for up to `DNS_MAX_RETRIES` 4 (`opt.h:1171`) and is not a stop safe point.
  - In-tree callers: `apps/user/tcp_client`, `apps/system/bin/ping`, `sdk/net/sntp.c:115`.
- **Header placement constraint.** ESP-IDF's lwIP ships its own `sys/socket.h`, `netinet/in.h`, `arpa/inet.h` and `netdb.h` on the kernel's include path (`components/lwip/port/include/`, `port/esp32xx/include/sys/socket.h`). The app include root `SDK_INCLUDE` is the kernel's public `kernel/duneos_kernel/include` (`tools/dbt/constants.py:7`, `builder.py:377`). App-facing standard headers placed there would shadow lwIP's in the kernel build.

## Scope

1. Standard header names for apps: `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>`, `<sys/uio.h>`. They carry the declarations and constants of `duneos/socket.h`, which keeps working (Q1).
2. New exports: `getsockname`, `getpeername`, and `recvmsg`/`sendmsg` (Q2). All `SYM_P` NET, under the same guard, translated fd → handle in `vfs_socket.c` like the other calls.
3. In libdune (no ABI): `gai_strerror` and `inet_ntoa` (Q8).
4. Header constants, frozen against lwIP:
   - `EAI_*` (and `HOST_NOT_FOUND`/`NO_DATA` if kept);
   - `FIONREAD`/`FIONBIO` (Q11);
   - `struct msghdr`/`struct iovec`/`MSG_TRUNC`/`MSG_CTRUNC` if Q2;
   - `O_NONBLOCK` equality between lwIP and the app libc.
5. Behaviour gaps:
   - blocking socket calls as stop safe points (Q3);
   - pointer validation on socket buffers (Q4);
   - `addrinfo` reclaimed at reap (Q5);
   - `socket()` before lwIP is up (Q6).
6. The DNS position, written down (Q7).
7. Profile additions — `getsockname`, `getpeername`, `gai_strerror`, `htonl`, `htons`, `ntohl`, `ntohs` — plus the regenerated inventory, docs and one additive ABI bump.

### Decided (the what, not the how)

- **lwIP stays behind the seam.** New lwIP calls live in `vfs/vfs_socket.c`; new exports live in `symbols.c`'s socket block. `test_lwip_confinement.py` keeps passing without a new exemption (ADR 013 addendum, "The seam").
- **ABI.**
  - New exports are additive: `DUNEOS_ABI_VERSION` +1 (10 if this lands before POSIX-05, otherwise the next free value).
  - No existing constant, struct or signature of `duneos/socket.h` changes value. Additions only, each frozen.
  - `inet_ntoa_r` stays exported.
- **Board condition kept.** Sockets remain a WiFi-build feature. Rows stay `partial` for the board condition only, and the header reason disappears.

## Acceptance criteria

- [ ] AC1 — **Standard headers.**
  - A probe source that includes only `<sys/socket.h>`, `<netinet/in.h>`, `<arpa/inet.h>` and `<netdb.h>` (never `duneos/socket.h`) and calls every EXT-SOCKETS function compiles with the app flags.
  - After `dbt posix --probe`, `tools/dbt/posix_probe.json` records `declared_by` as the standard header for each EXT-SOCKETS row.
  - `python3 tools/dbt.py flash kernel --build-only` passes with no new warning on `m5stack-cardputer` and `lilygo-t-embed-cc1101`, which proves the kernel build does not pick up the app headers.
  - `python3 tools/dbt.py buildall` passes, so existing `duneos/socket.h` users still build.
- [ ] AC2 — **Inventory.**
  - `posix_profile.yaml` gains `getsockname`, `getpeername` (`sys/socket.h`), `gai_strerror` (`netdb.h`), and `htonl`, `htons`, `ntohl`, `ntohs` (`arpa/inet.h`) under BSD_SOCKETS.
  - After `dbt posix`, the EXT-SOCKETS summary row reads **Absent 0**.
  - No row's limitation contains "declared by <duneos/socket.h>"; each `partial` socket row names only `CONFIG_DUNEOS_DRV_WIFI`.
  - The `htons` family reads `provided` (header).
  - `test_posix_inventory.py` and `dbt posix --check` pass.
- [ ] AC3 — **getsockname/getpeername**, in host test `tests/host/test_vfs_socket.c` (shipped bridge over the fake lwIP):
  - on a socket fd they return the fake lwIP's local or peer address and length;
  - on a non-socket native fd they return -1/`ENOTSOCK`;
  - on a closed fd they return -1/`EBADF`.
- [ ] AC4 — **recvmsg/sendmsg** (if Q2 is (a)), in the same host test:
  - a two-`iovec` `sendmsg` reaches the fake lwIP with both buffers;
  - `recvmsg` fills `msg_iov` and `msg_name`;
  - a non-socket fd gives `ENOTSOCK`.
- [ ] AC5 — **Frozen constants.** `socket_abi_freeze.c` gains a `_Static_assert` for:
  - every added constant and struct field (`EAI_*`, `FIONREAD`, `FIONBIO`, and `struct msghdr`/`iovec` layout if Q2);
  - lwIP's `O_NONBLOCK` equal to `<fcntl.h>`'s.
  
  `test_socket_abi_freeze.py` ties each literal to the header and fails when one recorded value is perturbed (negative test).
- [ ] AC6 — **libdune functions**, host test `tests/host/test_libdune_net.c`:
  - `gai_strerror` returns a distinct non-NULL string for each `EAI_*` lwIP can return and a generic one for an unknown code;
  - `inet_ntoa` of `0x0100007f` (network order) is `"127.0.0.1"`.
- [ ] AC7 — **Stop at a safe point** (Q3), host test (`test_vfs_socket.c`):
  - a task blocked in `recv`, `accept` or `connect` on a blocking socket, with no data, returns -1/`EINTR` once a stop request wakes it;
  - the wrapper completes the stop;
  - no lwIP call is left waiting on a deleted task.
  
  Board: in AC12, `run -b sock_smoke` (listening, blocked in `accept`) then `kill sock_smoke` logs the stop as completed at a safe point, not "forced after 1000 ms".
- [ ] AC8 — **Pointer validation** (Q4):
  - `recv(fd, (void *)1, 4, 0)` and `recvfrom` with an out-of-bounds buffer return -1/`EFAULT` without calling lwIP;
  - `send` and `sendto` validate their source the way `write` does (`symbols.c:316-318`);
  - verified on the board in `test_posix_sock`, and by a host test where the validation hook can be faked.
- [ ] AC9 — **addrinfo reclaimed** (Q5). Host test of the pure tracking:
  - a list returned to an app and not freed is released when the app is reaped;
  - `freeaddrinfo` of a tracked list untracks it;
  - `freeaddrinfo` of an untracked pointer is ignored (no double free).
- [ ] AC10 — **lwIP not started** (Q6). Host test:
  - with the "stack up" probe false, `socket()` returns -1/`ENETDOWN` and calls no lwIP function;
  - `getaddrinfo` returns `EAI_FAIL`.
- [ ] AC11 — **ABI, builds and gates.**
  - `DUNEOS_ABI_VERSION` +1 with a history line in `abi.h`, and `DUNEOS_VERSION_STRING`'s minor equals it.
  - No `SYM_P` row of `symbols.c:520-537` changes its name, function or bit (pytest on the git index).
  - `test_lwip_confinement.py`, `test_lwip_options.py` and `test_symcheck.py` pass.
  - `python3 tools/dbt.py test` is green.
- [ ] AC12 — **Board run** (CardPuter and T-Embed, WiFi initialised). `run test_posix_sock` ends `test_posix_sock: <N> checks, 0 failed`, exit 0. Over loopback 127.0.0.1 (Q12) it checks:
  - TCP listen/connect/accept;
  - `getsockname` after `connect` gives a non-zero local port;
  - `getpeername` gives 127.0.0.1 and the listener's port;
  - non-blocking `connect` (`fcntl(F_SETFL, O_NONBLOCK)`) returns `EINPROGRESS`, then `poll(POLLOUT)` and `getsockopt(SO_ERROR) == 0`;
  - `FIONREAD` reports the queued byte count;
  - a UDP `sendmsg`/`recvmsg` round-trip (if Q2);
  - `recv` into an invalid pointer gives `EFAULT`;
  - `getaddrinfo("127.0.0.1", "80", AI_NUMERICHOST)` succeeds;
  - `getaddrinfo("x", "http", …)` gives `EAI_SERVICE`, and `gai_strerror` prints it.
  
  With an association, a line also checks that `getaddrinfo` of a public name returns an IPv4 address.
  
  After the run: the AC7 `kill` check, `free` within 1 KiB of the start, and `ping` and `tcp_client` still working.
- [ ] AC13 — **Docs**, in the same change, with no internal IDs in `docs/`:
  - an ADR 013 addendum (Q9) recording the header placement, the new calls, the safe points and the DNS position;
  - ADR 062 S3 decision 6 amended if Q3 is (a);
  - the networking section of `docs/dev/writing-an-app.md` uses the standard headers;
  - `docs/dev/abi.md` lists the new exports;
  - `ROADMAP.md` POSIX-06 moves to `[~]` with a §6 board-run row, and `CHANGELOG.md` gets an entry;
  - `test_wiki_is_product_docs.py` passes.

## Out of scope

- The console passthrough limit on `select` (a console fd mixed with a native fd is `EINVAL`), which is VFS-NATIVE-01 S5. The purge of `esp_vfs`.
- Vendoring lwIP (ADR 013 addendum: at the first non-ESP-IDF target). IPv6. `getnameinfo`, `gethostbyname`, `socketpair`, `AF_UNIX`.
- A resolver in userspace, `/etc/hosts`, `/etc/services`, configurable DNS servers (Q7).
- Sockets on a board without `CONFIG_DUNEOS_DRV_WIFI` (Q10).
- Removing or renaming `duneos/socket.h` or `inet_ntoa_r`. Changing any existing frozen value.
- TLS, raw 802.11 (`/dev/raw80211`), WiFi association itself (N3).
- bspgen-generated files and `sdkconfig.defaults` (the lwIP options record is unchanged).

## Risks

- **Header shadowing.** Standard names in a directory the kernel also includes would replace lwIP's own `sys/socket.h` in the kernel build. AC1's kernel build is the guard. Q1 keeps them out of `kernel/duneos_kernel/include`.
- **`struct iovec` clash.** lwIP defines `struct iovec` in `lwip/sockets.h:128`, and a future PicoLibc `sys/uio.h` would too. The app-side definition must be single, and frozen against lwIP's.
- **Safe points inside lwIP.** Making blocking calls interruptible must not delete or abandon a task while it holds a netconn mutex or a pending `tcpip` API message. A wrong design moves the ADR 060 starvation or leak class into the network path. This needs a host test plus the board run, and LEG-37 applies (network path, both boards).
- **Kernel heap on the CardPuter.** Tracking `addrinfo` must allocate nothing per lookup beyond lwIP's own result, with about 25 KB free and WiFi up. Fixed-size bookkeeping per slot is preferable.
- **Reuse of the `ENETDOWN` guard.** If lwIP is later started at boot, the guard becomes dead code. Q6 records the choice.
- **ABI ordering with POSIX-05.** Both specs add exports. Whichever lands second takes the next value.
- **The DNS line depends on association.** N3's association is waiting on the owner's credentials (CLAUDE.md, Phase 27 row). The loopback lines do not depend on it.

## Open questions

- Q1 — Where the standard headers live:
  - (a) a directory on the app include path only, added by dbt (for example `sdk/net/include/posix/`), whose headers include or split `duneos/socket.h`;
  - (b) `kernel/duneos_kernel/include/`;
  - (c) none: keep `duneos/socket.h` only, so the rows stay partial.
  
  Default: (a). (b) collides with ESP-IDF lwIP's headers in the kernel build.
- Q2 — `recvmsg`/`sendmsg`: (a) export now, with `msghdr`/`iovec` frozen and `msg_control` passed to lwIP as it is; (b) defer.
  Default: (a). They are the last two absent profile rows, and lwIP already implements them (`sockets.c:1326, 1467`).
- Q3 — Blocking `recv`/`recvfrom`/`accept`/`connect`/`send`: (a) make them stop safe points; (b) keep ADR 062 S3 decision 6, a forced delete after 1000 ms.
  Default: (a). ADR 060's contract is that a stop ends at a safe point, and every other blocking wrapper already honours it.
- Q4 — Pointer validation on socket buffers: (a) `recv`/`recvfrom`/`send`/`sendto` buffers, as `read`/`write`; (b) also the `sockaddr`/`optval` arguments; (c) none.
  Default: (a). It matches the existing read/write rule. (b) can follow if a crash shows the need.
- Q5 — `getaddrinfo` results of a killed app: (a) tracked per slot and freed at reap; (b) left as a leak, documented.
  Default: (a). Every other resource an app holds is reclaimed at reap, and the leak is in the kernel heap.
- Q6 — `socket()` before lwIP is started: (a) refuse with `ENETDOWN`; (b) start lwIP lazily on the first socket call; (c) leave it unmeasured.
  Default: (a). It is the CLAUDE.md rule "kernel wrappers must pre-flight what IDF would check", and it costs no RAM until WiFi is wanted.
- Q7 — DNS position:
  - (a) lwIP's resolver only, IPv4, numeric services, servers from DHCP, no hosts or services file, blocking with lwIP's retries;
  - (b) add `/etc/hosts`;
  - (c) a server setting in the settings app.
  
  Default: (a), written in the ADR addendum and the networking doc. (b) and (c) go to the backlog.
- Q8 — `inet_ntoa`: (a) libdune over `inet_ntoa_r` with one per-app static buffer (non-reentrant, as POSIX allows); (b) a new export.
  Default: (a). No ABI, and it needs NET like `inet_ntoa_r`.
- Q9 — Record: (a) an ADR 013 addendum; (b) a new ADR.
  Default: (a). It completes the socket ABI that ADR 013 owns.
- Q10 — Sockets on a board with Ethernet and no WiFi:
  Default: out of scope. No such board exists (every board with a network declares `wifi:`). Record it as an open item in the ADR addendum.
- Q11 — `FIONREAD`/`FIONBIO` in the header: (a) yes, frozen; (b) no, apps use `fcntl` and `poll`.
  Default: (a). `ioctl` already reaches `lwip_ioctl`, and apps cannot name the request today.
- Q12 — Board-run network: (a) loopback 127.0.0.1 after `duneos_wifi_init` (lwIP's loop interface is on by default: Kconfig `LWIP_NETIF_LOOPBACK` default y, `lwipopts.h:804-805`), with the DNS line only when associated; (b) an associated AP for every line.
  Default: (a). It removes the dependency on N3's credentials for everything except DNS.
