# ADR 013 — Network architecture: POSIX sockets + vendored lwIP + per-medium HAL

**Status:** Accepted · 2026-05-19

## Context

DuneOS exposes BSD sockets (Phase 14) over the lwIP stack that ESP-IDF provides. This works on a single SDK; it does not scale to the targets the roadmap commits to:

- **ESP32-S3 / C6 (Phase 28)** — Xtensa or RISC-V, both under ESP-IDF with esp_wifi + esp_netif + bundled lwIP. Different ISAs, same SDK plumbing.
- **RP2040 / Pico W (Phase 29)** — CYW43439 WiFi chip on SPI, driven by `cyw43-driver`. pico-sdk ships its own lwIP, wired through `pico_cyw43_arch_lwip_*`.
- **STM32H7 + LAN8720 RMII (future)** — MAC integrated in the SoC + external PHY over MDIO. STM32Cube ships HAL but no TCP/IP stack.
- **Linux simulator (Phase 26)** — pthread + PicoLibc; needs sockets to work for host-side tests.

Each platform brings its own stack and its own driver-to-stack wiring. Without a designed boundary, every port reinvents the lwIP integration, the WiFi state machine, the netif registry — and apps would silently see different socket behaviour across platforms.

The Linux pattern (`socket()` → BSD layer → TCP/IP stack → `struct net_device` registry → driver) is the proven model. We adopt it, but with two MCU-specific adjustments:

1. The control plane (associate to SSID, get link speed, scan APs) is too medium-specific to fit one HAL — Linux uses `ioctl(SIOCSIWFREQ)` + netlink, which is a mess. We split by medium instead.
2. We use lwIP's `struct netif` directly as the registry primitive rather than wrapping it. Adding a `duneos_netif_t` wrapper buys nothing while lwIP is the only stack we target.

## Decision

**Three layers, two HALs, one vendored stack.**

```
Apps                    POSIX sockets (libdune wrappers, existing)
  │
BSD socket layer        socket(), connect(), poll(), select() (Phase 27)
  │
TCP/IP stack            lwIP — ESP-IDF's on ESP-IDF targets; vendored in third_party/lwip
                          at the first non-ESP-IDF target (addendum 2026-12-17)
  │
struct netif            lwIP's native interface registry — used directly
  │
Link layer drivers      kernel/duneos_kernel/src/drivers/net/
                          wifi_esp.c, wifi_cyw43.c, eth_rmii.c, …
  │
HAL (control plane)     kernel/duneos_kernel/include/duneos/hal_wifi.h
                                                       /hal_eth.h
                                                       /hal_phy.h
  │
Per-arch backend        arch/<arch>/hal/hal_wifi.c, hal_eth.c, …
```

**`hal_wifi.h`** — control plane only, pure C (no esp_wifi types, no cyw43 types):

```c
int  hal_wifi_init(const hal_wifi_config_t *cfg);
int  hal_wifi_scan(hal_wifi_ap_info_t *out, size_t max, int *count);
int  hal_wifi_connect_sta(const char *ssid, const char *psk);
int  hal_wifi_disconnect_sta(void);
int  hal_wifi_start_ap(const char *ssid, const char *psk, uint8_t channel);
int  hal_wifi_get_rssi(int8_t *out);
void hal_wifi_set_event_cb(void (*cb)(int event, void *ctx), void *ctx);
```

The kernel driver `wifi_esp.c` / `wifi_cyw43.c` calls these. The HAL implementation (`arch/<arch>/hal/hal_wifi.c`) wraps esp_wifi on ESP32, cyw43_driver on RP2040.

**`hal_eth.h`** — Ethernet MAC control, plus a separate **`hal_phy.h`** for MDIO PHY abstraction:

```c
// hal_eth.h — MAC control
int  hal_eth_init(const hal_eth_config_t *cfg);
int  hal_eth_set_link_state(bool up);
int  hal_eth_get_stats(hal_eth_stats_t *out);
void hal_eth_set_rx_cb(void (*cb)(const uint8_t *data, size_t len, void *ctx), void *ctx);
int  hal_eth_tx(const uint8_t *data, size_t len);

// hal_phy.h — MDIO PHY abstraction (LAN8720, KSZ8081, RTL8201, …)
int  hal_phy_read(uint8_t phy_addr, uint8_t reg, uint16_t *out);
int  hal_phy_write(uint8_t phy_addr, uint8_t reg, uint16_t value);
int  hal_phy_get_link(uint8_t phy_addr, hal_phy_link_t *out);   // up/down, speed, duplex
```

Each PHY chip has a small file (e.g. `arch/<arch>/hal/phy/lan8720.c`, ~50 lines) implementing the standard MII registers + chip-specific quirks. The MAC driver doesn't know which PHY it talks to — it goes through MDIO.

**Link layer driver** registers a `struct netif` (lwIP-native) and bridges:

```c
// kernel/duneos_kernel/src/drivers/net/wifi_esp.c
static struct netif s_wlan0_netif;

static err_t wlan0_linkoutput(struct netif *nif, struct pbuf *p) {
    // Called by lwIP to send a packet; hand off to hal_wifi internal tx
    return hal_wifi_tx_packet(p->payload, p->tot_len) == 0 ? ERR_OK : ERR_IF;
}

static void wlan0_rx_cb(const uint8_t *data, size_t len, void *ctx) {
    struct pbuf *p = pbuf_alloc(PBUF_RAW, len, PBUF_POOL);
    memcpy(p->payload, data, len);
    s_wlan0_netif.input(p, &s_wlan0_netif);  // hands to lwIP
}

void drv_wifi_register(void) {
    netif_add(&s_wlan0_netif, /*ip*/, /*nm*/, /*gw*/, NULL,
              wlan0_init_cb, tcpip_input);
    netif_set_default(&s_wlan0_netif);
    hal_wifi_set_event_cb(on_wifi_event, NULL);
}
```

Note: a richer `hal_wifi.h` would also expose `hal_wifi_tx_packet(buf, len)` and an RX callback the driver registers — kept brief here. The full surface lives in the header, not in this ADR.

**Loopback `lo`** is always created at kernel init (lwIP provides it natively). Useful for tests without hardware.

**Vendored lwIP** — `third_party/lwip` git submodule, compiled per target by the toolchain plugin. Binding from the first non-ESP-IDF target (amended 2026-12-17, see the addendum below; it used to read "from Phase 27"). Until then, ESP-IDF's lwIP is fine on ESP32-S3 and the smoke test is not yet building anywhere else.

**Apps use BSD sockets unchanged.** Existing exports in `kernel/duneos_kernel/include/duneos/socket.h` stay. `getaddrinfo`, `gethostname` get added to libdune (lwIP provides them).

**`/dev/raw80211`** keeps working as today — it bypasses the IP stack entirely for 802.11 frame injection (security testing). Independent of this ADR.

**Network config API beyond sockets:**

```c
int duneos_netif_set_ip(const char *ifname, ip4_addr_t ip, ip4_addr_t nm, ip4_addr_t gw);
int duneos_netif_set_dns(const ip4_addr_t *dns_servers, int count);
int duneos_netif_get_status(const char *ifname, duneos_netif_status_t *out);
int duneos_netif_list(char names[][16], int max);
```

This replaces the Linux `ioctl(SIOCGIFFLAGS)` + netlink mess with a clean DuneOS API. `apps/system/bin/ifconfig` consumes it.

### board.yaml extension

```yaml
network:
  wifi:
    chip: esp32_wifi          # or cyw43439, or none
    sta: true
    ap: true
  ethernet:
    chip: rmii_lan8720        # or w5500_spi, or none
    mac_address: derived
    phy_addr: 1               # MDIO address (RMII only)
```

`bspgen` emits `CONFIG_DUNEOS_DRV_WIFI_ESP=y` / `CONFIG_DUNEOS_DRV_ETH_RMII=y` / etc. from these sections. The kernel driver compiled is selected by the Kconfig; the HAL backend by `arch.cmake`.

## Consequences

- Phase 27 (VFS native + networking) is now explicitly scoped: it creates `hal_wifi.h` / `hal_eth.h` / `hal_phy.h`, rewrites `drv_wifi.c` to register a `struct netif` directly, replaces `esp_netif` usage. Vendoring lwIP moved out of it (addendum 2026-12-17). The phase's TODO list gains concrete file targets.
- Phase 29 (RP2040) gains a clear contract: add `arch/arm_cortex_m/hal/rp2040/hal_wifi.c` wrapping cyw43_driver, plus the SPI/PIO bus setup. No kernel rewrite needed; `wifi_cyw43.c` driver looks essentially identical to `wifi_esp.c`, only the HAL changes.
- Apps remain unchanged across all ports — `socket(AF_INET, ...)` works everywhere. Phase 14 BSD socket exports stay valid.
- `esp_netif` (ESP-IDF wrapper around lwIP `struct netif`) is **removed** from the dependency surface in Phase 27. This reduces ESP-IDF coupling — one less component to abstract away.
- Loopback always available → tests can use `127.0.0.1` without networking hardware. Useful for [[ADR-012]] host-side tests.
- DHCP / DNS clients (lwIP-provided) stay activated by `wifi_daemon`, no separate work needed. SNTP is not: it runs as a userspace client in `wifi_daemon` instead, see [ADR 053](053-wall-clock-sntp-in-userspace.md).
- `duneos_netif_wait_ip()` (existing kernel symbol) gets reimplemented over `struct netif` flags + an OSAL semaphore. Same API, decoupled implementation.

### Addendum — `poll()` and the `vfs.h` return type, ahead of the native VFS

The VFS slice landed first, over `esp_vfs`, which stays for now (ABI 8). `poll()` on `/dev` is a translation onto `select()`, which already spans `/dev` fds and lwIP sockets through the `esp_vfs` bridge (`vfs_poll.c`; [ADR 060](060-stop-is-a-request.md) addendum for its stop semantics); `vfs.h` now returns `int`/-errno ([ADR 001](001-error-model.md)). The native `duneos_vfs` that replaces `esp_vfs` waits for the socket work, because exported `select()`/`poll()` must keep waiting on both fd kinds in one call.

### Out of scope for this ADR

Documented here for clarity, deferred to future ADRs when a real board needs them:

- **W5500 / ENC28J60 SPI Ethernet chips** — would live as a userspace lib in `sdk/network/` if used by one app, or as a kernel driver `eth_w5500.c` if shared. Decision postponed until a board ships with one.
- **LoRa-IP (6LoWPAN)**, **Thread**, **Zigbee**, **802.15.4** — when a stack is embedded (OpenThread, etc.), it registers a `struct netif` just like WiFi. Until then, those radios are datagram drivers like `/dev/raw80211`.
- **Bluetooth Classic / BLE** — not an IP network device; separate subsystem (Linux precedent: BlueZ is independent of the network stack). A future ADR will define the BLE GATT API; ADR 013 does not cover it.
- **VPN, packet filtering, firewalls, traffic shaping** — out of scope on MCUs of this size. Apps that need them link a userspace lib.

## Alternatives

- **Wrap `struct netif` in `duneos_netif_t`** — rejected. Adds a layer of indirection that buys nothing while lwIP is the only stack we target. If we ever swap stacks (PicoTCP, …), the abstraction is the wrong shape (PicoTCP doesn't have an `input` callback pattern); we'd rework it anyway.
- **PicoTCP instead of lwIP** — considered, rejected. lwIP has the larger community, better SDK integration on ESP-IDF and pico-sdk, more deployment evidence. PicoTCP is a viable alternative if lwIP becomes problematic, but vendoring two stacks today is yak-shaving.
- **Use `esp_netif` as the cross-platform netif abstraction** — rejected. It's ESP-IDF-specific by name and contract; using it on RP2040 means dragging an ESP-IDF type into pico-sdk land. lwIP's `struct netif` is the actually-portable primitive.
- **One unified `hal_net.h` covering both WiFi and Ethernet** — rejected. WiFi operations (scan, associate, RSSI) and Ethernet operations (link speed, MDIO PHY) don't overlap meaningfully. Forcing them into one HAL produces a wide interface where each backend implements 50% as `-ENOSYS`. The Linux precedent is similar — `iw` and `ethtool` are separate tools for a reason.
- **Linux `ioctl(SIOCSIWFREQ)` + netlink for interface config** — rejected. Notoriously over-engineered, hard to expose cleanly through the DuneOS ABI, and apps written against it would not be portable to non-Linux DuneOS targets.

## Addendum — WiFi owns its `struct netif` (Phase 27, N3)

`wifi_netif.c` registers the WiFi STA interface with `netif_add()` and `tcpip_input`; `linkoutput` calls `hal_wifi_tx_packet()`, received frames are copied into pbufs from `hal_wifi_set_rx_cb()` and handed to `netif->input`. `drv_wifi.c` starts the TCP/IP thread (`tcpip_init`) and keeps the radio control plane; DHCP is `dhcp_start()` on link up. IP-up is read from lwIP's extended netif callback, which feeds `duneos_netif_wait_ip()` (same symbol, same level-triggered fast path). The ESP-IDF bundled lwIP is kept: vendoring stays a later stage, and the change is ABI-neutral. `esp_netif` remains only for the plain-ESP32 Ethernet HAL. IPv6 link-local is not enabled on this interface.

## Addendum — which lwIP, decided before the port (2026-12-17)

*(Superseded on which copy runs: upstream lwIP on every target since the last addendum. The seam and the options record below stand.)*

Owner decision, option A of `specs/SPEC-net-lwip-01-stack-decision.md`. It **amends** the vendoring
clause above (it read "Decision binding from Phase 27"; it now reads "binding from the first
non-ESP-IDF target") and the stack line of the diagram; every other sentence of this ADR that says lwIP
is vendored in Phase 27 is superseded by this section.

| Option | What it means | For the ESP32-P4 port (Phase 28) | For a non-ESP-IDF port | Retained? |
| --- | --- | --- | --- | --- |
| **A** | ESP-IDF's lwIP on ESP-IDF targets, behind a narrow seam; upstream lwIP vendored at the first non-ESP-IDF target | Nothing extra: the same component runs on RISC-V, and `esp_hosted` keeps the stack it is built against | One port to write, once, against a confined seam | **Yes** |
| B | Vendor upstream lwIP now, everywhere | Must keep IDF's port pieces (hooks, `sockets_ext`, dhcpserver) or stub `esp_netif`, which `esp_wifi` requires; `esp_hosted` is built against IDF's | Same stack everywhere | No: in practice a fork of IDF's `lwip` component, re-merged at every ESP-IDF upgrade, re-validating every board's network path (LEG-37) for no new capability |
| B' | Vendor espressif/esp-lwip as a submodule | As A | Brings ESP-specific patches to ports that do not need them | No: only the name of who owns the fork changes |
| C | Another stack (picoTCP, ...) | Reworks the `struct netif`-as-registry decision | Same | No: rejected above (smaller community, no ESP or pico integration) |
| D | Each SDK's own lwIP (pico-sdk, Cube) | As A | Per-SDK versions and options | No: contradicts "same stack, same behaviour" |

**Why A.** The port the milestone gates is an ESP-IDF port, so vendoring now buys it nothing.
`esp_wifi` and the hosted-WiFi components are built against ESP-IDF's `lwip` (`esp_wifi` PRIV_REQUIRES it),
so replacing it means forking that component. Portability comes from the seam, not from whose copy of
lwIP sits below it: the kernel owns the WiFi `struct netif` (N3), sockets are kernel exports, and the app
socket ABI is frozen. "Same stack everywhere" now means the same lwIP API and version line, the options
record below, and that frozen ABI. Vendoring happens once, for the first target with no lwIP of its own
to reuse, against an interface already confined.

**The trigger.** `third_party/lwip` (the upstream 2.2.x release matching ESP-IDF's base, so both builds
share one API line) arrives with the first non-ESP-IDF target (Phase 29, or the host simulator), with a
DuneOS `sys_arch` on the OSAL and the options record below as its configuration. Not before.

See [ADR 078](078-third-party-stacks.md) for how the vendored lwIP and mbedTLS are pinned and tracked (`third_party/DEPENDENCIES.yaml`), and for the owner's 2026-12-20 order: vendored on the ESP-IDF targets first, never two copies in one image.

**The seam, enforced by tests** (`tools/dbt/tests/`):

- *Include confinement* (`test_lwip_confinement.py`). Only the socket bridge (`vfs/vfs_socket.c`), the
  socket export block of `symbols.c`, `wifi_netif.c` (and a future `*_netif.c` for Ethernet), the
  compile-time freeze below, and `arch/*/hal/hal_lwip*.c` and `arch/*/hal/lwip_start*.c` (the stack start) include a `lwip/` header. No
  file is exempt.
- *No ESP-IDF port identifier under `kernel/`*: `lwip_default_hooks`, `esp_netif`, `CONFIG_LWIP_`,
  `sockets_ext` and `vfs_lwip` are named outside comments by no file of `kernel/` (the same exemption).
  lwIP's own `esp_vfs` registration (`esp_vfs_lwip_sockets_register`) is never named in `kernel/`, and
  the ESP-IDF file that called it is not in the image (addendum below, lwIP on the OSAL).
- *The socket ABI is frozen against the compiled lwIP* (`kernel/duneos_kernel/src/drivers/net/socket_abi_freeze.c`,
  `test_socket_abi_freeze.py`): every constant, typedef and struct field of `duneos/socket.h` is a
  `_Static_assert` against the lwIP the kernel sees, and the test ties each literal to the header. The
  freeze found that the header's `MSG_OOB`, `MSG_PEEK`, `MSG_WAITALL` and `MSG_DONTWAIT` (Linux's 0x01, 0x02,
  0x08, 0x40) were not lwIP's, so an app passing `MSG_PEEK` asked lwIP for `MSG_WAITALL` and
  `MSG_DONTWAIT` was unknown to it. They now are lwIP's (`MSG_PEEK` 0x01, `MSG_WAITALL` 0x02, `MSG_OOB`
  0x04, `MSG_DONTWAIT` 0x08), which bumped `DUNEOS_ABI_VERSION` to 9; no app in the tree passed a `MSG_*` flag.

**lwIP options record.** The options DuneOS depends on, and why. Their values have one copy, for every chip: `kernel/duneos_kernel/include/duneos/backend/lwip/lwipopts.h`, and the kernel's Kconfig for the ones a board may change (`test_lwip_options.py`).

| Option | Why |
| --- | --- |
| `LWIP_IPV6` | No IPv6 on this class of device; saves RAM, and `INET6_ADDRSTRLEN` is then absent |
| `MEMP_NUM_NETCONN`, `LWIP_SOCKET_OFFSET` | The sockets open at once, and lwIP's own socket numbers above every fd (the native fd table numbers what apps see) |
| `TCPIP_MBOX_SIZE` | The TCP/IP thread's mailbox: every frame and every call goes through it |
| `DEFAULT_TCP_RECVMBOX_SIZE`, `DEFAULT_UDP_RECVMBOX_SIZE` | Per-socket receive mailboxes |
| `TCP_WND`, `TCP_SND_BUF` | A window and a send buffer of two full segments (ADR 030, WiFi frugal memory); a board with a fast link raises the window |
| `LWIP_SO_RCVBUF` | `ioctl(FIONREAD)` counts the bytes queued on a TCP socket through the receive counter this option compiles in |
| `TCP_SNDLOWAT` | A TCP socket is writable as soon as one byte of its send buffer is free. With lwIP's default a two-segment buffer reads writable only when empty, so a sender of small blocks waits for the peer's delayed ACK every round (about 12 kB/s at 1024 B against 184 kB/s at 2880 B) |
| `LWIP_NETCONN_SEM_PER_THREAD`, `LWIP_NETCONN_FULLDUPLEX` | A task reads a socket that another one closes |
| `MEM_LIBC_MALLOC`, `MEMP_MEM_MALLOC`, `MEMP_NUM_TCP_PCB` | Memory from the heap, nothing reserved, and a bound on the connections, the closing ones included |
| `LWIP_TIMERS_CUSTOM` | Timers that run only with work to do: an idle stack wakes once a second |

**Open, stated plainly.** Whether `esp_wifi_remote` / `esp_hosted` on the ESP32-P4 expose the raw-frame
hooks N3's data path uses (`esp_wifi_internal_tx` and `reg_rxcb` behind `hal_wifi_tx_packet` and
`hal_wifi_set_rx_cb`) is not verified. It is independent of who owns lwIP (it is true under every option)
and is checked first thing in Phase 28. The Pico W contradiction (a userspace CYW43 driver in the ROADMAP,
a kernel `wifi_cyw43.c` in this ADR) is left to Phase 29.

## Addendum — sockets are native fds (Phase 27, VFS-NATIVE-01 S3)

`socket()` and `accept()` return fds of the kernel's native table, not lwIP's numbers
([ADR 062](062-native-vfs.md), decisions 6 and S3). lwIP is called from one file, `vfs/vfs_socket.c`;
the socket exports of `symbols.c` name its `duneos_sock_*` functions. lwIP's own registration with `esp_vfs`
is not made (it was in ESP-IDF's `sys_arch.c`, which DuneOS does not link), so lwIP takes no `esp_vfs` slot and
the abort the slot count caused cannot happen. One `select()` or `poll()` waits on a device and a socket
together on the kernel's wait queues: the socket's netconn callback is wrapped so that lwIP's own
callback runs first and the same event is then raised on those queues, so no loop polls. The WiFi path
and the app socket ABI are unchanged.

## Addendum — sockets for an app: headers, names, safe points, DNS (POSIX-06, 2026-12-17)

**Header names.** An app includes the standard names: `<sys/socket.h>`, `<netinet/in.h>`, `<netinet/tcp.h>`,
`<arpa/inet.h>`, `<netdb.h>` and `<sys/uio.h>`. They live in `sdk/net/include/posix/` and each one includes
`<duneos/socket.h>`, which stays the single copy (nothing in it changed value). The directory is on an app's
include path and on the POSIX probe's, added by `dbt` (`APP_STD_INCLUDE`), and never on the kernel's: ESP-IDF's
lwIP ships headers of the same names, and `kernel/duneos_kernel/include/` would shadow them in the kernel build.
The toolchain's PicoLibc has none of these headers.

**New calls.** `getsockname`, `getpeername`, `sendmsg` and `recvmsg` are `SYM_P(..., NET)` rows under the WiFi
guard, translated fd to handle in `vfs_socket.c`; on an fd that is open and not a socket they answer `ENOTSOCK`,
on a closed one `EBADF`. `msg_control` goes to lwIP as it is. `getaddrinfo` and `freeaddrinfo` keep their names
and signatures and are now the bridge's wrappers: a list handed to an app is remembered with its task in a fixed
table (16 entries, nothing allocated per lookup; a full table is `EAI_MEMORY`), `freeaddrinfo` forgets it and
ignores a pointer it does not know, and the supervisor releases what is left when it reaps the task. A lookup
before lwIP is running (`duneos_net_stack_up()`, true once `duneos_wifi_init` started it) is `EAI_FAIL`, and
`socket()` is `ENETDOWN`. `gai_strerror` and `inet_ntoa` are libdune's (no ABI); `inet_ntoa` goes through
`inet_ntop` because the exported `inet_ntoa_r` is lwIP's `ip4addr_ntoa_r`, which takes the address by pointer
where `<duneos/socket.h>` declares it by value (nothing in the tree calls it). `EAI_*`, `FIONREAD`, `FIONBIO`,
`MSG_TRUNC`, `MSG_CTRUNC`, `struct iovec`, `struct msghdr` and `O_NONBLOCK` (lwIP takes the libc's) are frozen
against the compiled lwIP in `socket_abi_freeze.c`.

**Safe points.** Blocking socket calls are stop and signal safe points ([ADR 062](062-native-vfs.md), S3 decision
6, amended): the bridge never waits inside lwIP; it asks without waiting and sleeps on the native wait queues in
slices of `DUNEOS_STOP_SLICE_MS`, taking the supervisor's safe point between attempts, where it holds nothing of
lwIP's. `recv`, `recvfrom`, `send` and `sendto` refuse a buffer outside the app with `EFAULT`, as `read` and `write` do.

**DNS position.** The resolver is lwIP's and nothing more: IPv4, numeric service names (`"80"`; a name such as
`"http"` is `EAI_SERVICE`), servers from the DHCP lease, no hosts or services file. A lookup blocks the calling task
for lwIP's retries and is not a safe point. A resolver in userspace, `/etc/hosts` and a server setting are in
[the backlog](../backlog.md).

**Open.** Sockets exist on a board with a network link: `CONFIG_DUNEOS_NET`, set by `CONFIG_DUNEOS_DRV_WIFI` or
`CONFIG_DUNEOS_DRV_ETH` (ADR 079, addendum of 2026-12-22). If lwIP is ever started at boot, `duneos_net_stack_up()` is always
true and its guard dead code.

## Addendum — what the WiFi HAL grew by (OSAL-04, 2026-12-17)

`drv_wifi.c` no longer calls ESP-IDF, so `hal_wifi.h` gained exactly the calls it used to make on raw `esp_wifi`:
`hal_wifi_survey()` (a scan with a passive or active type, keeping the backend's per-channel dwell),
`hal_wifi_stop()`, `hal_wifi_get_mac()`, `hal_wifi_get_ap_info()` (the associated AP's SSID, BSSID, RSSI) and the
raw-frame pair `hal_wifi_raw_ready()` / `hal_wifi_raw_tx()` that `/dev/raw80211` uses. `hal_wifi_init()` is now the
one bring-up (NVS, event loop, driver, mode); the duplicate in the driver is gone. Starting lwIP's TCP/IP thread, with
ESP-IDF's TCP ISN hook, is the one-function seam `hal_lwip_start()` (`duneos/hal_lwip.h`): the ESP-IDF stack-start
file under `arch/xtensa_esp32s3/hal/` is where the lwIP options of this addendum's seam stay confined. The header
stays free of any `esp_*` type and every prototype returns `int` 0 / -errno. No ABI change.


## Addendum — WiFi through a companion chip (PORT-P4-05)

The Guition JC4880P443C has no radio on its ESP32-P4; an ESP32-C6 on the SDMMC controller's slot 1 carries it. `hal_wifi_hosted.c` implements `hal_wifi.h` over esp_hosted 2.11.7 and esp_wifi_remote 1.6.5 (pinned): control through the remote `esp_wifi_*` calls, frames through the weak `esp_wifi_internal_tx` / `esp_wifi_internal_reg_rxcb` hooks the remote component supplies, so lwIP stays ours and no esp_netif exists on the WiFi path. The driver, `wifi_netif.c` and the seam are unchanged. The controller is created once, by whoever asks first (the SD card or the companion), through a linker wrap on `sdmmc_host_init`.

## Addendum — the soft-AP (WIFI-AP-01)

The kernel can run an access point next to the station. `duneos_wifi_ap_start/stop/status/clients` (permission `NET`, ABI 12, additive) drive `drv_wifi.c`, whose AP state machine (down, busy, up) has one owner pid and is stopped by the supervisor when that slot is reaped. The driver, not the HAL, switches the radio to APSTA and back, so a backend that answers `-ENOTSUP` (the hosted ESP32-C6) is refused before any netif exists. `wifi_ap_netif.c` is a second static `struct netif` at 192.168.4.1/24 with no gateway; it is never the default netif. The DHCP server crosses a seam, `hal_lwip_dhcps_start/stop/lease` (`hal_lwip.h`), implemented over ESP-IDF's `dhcpserver` under `arch/xtensa_esp32s3/hal/` only and run on the TCP/IP thread; the pool is .2 to .9 and neither a router nor a DNS option is offered, so a phone keeps its mobile data.

- `duneos_wifi_ap_status_t` is 76 bytes (`owner_pid` 0, `ssid` 4, `ip` 37, `netmask` 53, `up` 69, `open` 70, `channel` 71, `stations` 72, `reserved` 73) and `duneos_wifi_ap_client_t` is 22 (`mac` 0, `ip` 6); a host test freezes both.
- The station keeps the default route. An address overlap between the station and 192.168.4.0/24 refuses the start with `-EADDRINUSE`; no router fallback is offered.
- Bring-up needs 16 KiB of free internal RAM (`WIFI_AP_MIN_FREE_INTERNAL`), refusing with `-ENOMEM` before the radio is touched. The value is a placeholder until the board measurement.
- WiFi credentials are kept in RAM (`esp_wifi_set_storage(WIFI_STORAGE_RAM)`) and the `wifi_config_t` copy is wiped after use; the passphrase is never logged.

## Addendum — interfaces are a kernel layer (NET-CORE-01)

Every link registers a named interface with one registry that owns its lwIP `struct netif`, address, flags, metric, DHCP server and default route; apps see it through Linux's interface ioctls on any socket, `getifaddrs` and the `NET_ADMIN` bit, all in [ADR 079](079-network-interfaces-netdev-layer.md) (ABI 13). A request to the TCP/IP thread is driver-owned and bounded, never on the caller's stack.

## Addendum — lwIP on the OSAL (2026-12)

lwIP's operating system layer is DuneOS's own: `drivers/net/lwip_sys_arch.c` and `duneos/backend/lwip/arch/sys_arch.h`, which call `duneos/osal.h` and nothing else, so one file serves every scheduler. ESP-IDF's `port/freertos/sys_arch.c` is not in the image.

- A mailbox is an osal queue of pointers, a mutex an osal mutex, the TCP/IP thread an osal task with the stack and the priority lwIP's options give and no core of its own, as before.
- lwIP embeds a semaphore in its structures and passes its address. The type is therefore the OSAL's caller-owned semaphore, and `osal.h` now says that its handle is its address.
- The semaphore each task waits on in a socket call is `osal_task_sem()`, freed with the task. The WiFi driver uses the same one: a task is in one call or the other, and both wait without a limit for exactly one signal, so none is left behind.
- The short protected sections are a critical section, where ESP-IDF's port takes a mutex: each socket call has several, and none of those that run waits or signals (the one that would wakes lwIP's own `select()`, which nothing calls).

## Addendum — upstream lwIP on every target (2026-12-27)

Owner's decision, against option A above, which waited for the first chip that is not Espressif's: `third_party/lwip` is upstream's own tree, unpatched, on every board. ESP-IDF's copy is upstream 2.2.0 with 94 commits of its own; none of them is in the image any more.

**Which revision.** The newest commit of upstream's master when it is taken, not the last tag. 2.2.1 is of February 2025 and lacks fixes that a remote station can reach:

| Commit | What it closes |
| --- | --- |
| `777e6d40` | a remote stop of the board through a TCP FIN after the window is trimmed |
| `3b94c1ab` | a segment outside the window accepted with the out-of-order queue on |
| `6a3a9442` | missing sequence checks while a connection opens |
| `d5523bbf`, `102f8ffb` | IPv4 and UDP headers read before their length is checked |
| `dc08cf7e` | the same in ARP |
| `73b45e26` | a DHCP option read past its buffers |
| `6613c7e8` | an assertion on a socket closed by another task, the mode DuneOS uses |

The revision and its date are in `third_party/DEPENDENCIES.yaml`. Upstream's unit tests pass on it before it is taken.

**How it is built.** `kernel/duneos_kernel/lwip.cmake` lists the sources and `backend/lwip/` holds `lwipopts.h` and `arch/`, for any SDK. On ESP-IDF, `platform/esp_idf/lwip` is a component with the name of ESP-IDF's, which it replaces; only the components the kernel requires are compiled.

**What Espressif's copy did that DuneOS uses, now on our side**, through the places lwIP leaves for it:

- `lwip_timers.c`: a periodic timer counts only while it has work. It also shortens the wait before a lost DHCP request is repeated, and keeps calling for a server near the end of a lease.
- `lwip_memp.c`: the bound on the number of connections with memory from the heap; the oldest half-closed one makes way.
- `lwip_acd.c`: an offered address is checked with two ARP probes in one second. RFC 5227's full detection takes five to nine.
- `lwip_hooks.c`: the client identifier in DHCP requests, and the first sequence number of a connection (RFC 6528).
- `dhcp_server.c`: the access point's DHCP server. It offers no DNS server; ESP-IDF's announced the board itself.
- A socket call by a task with no memory for its semaphore is refused before it reaches lwIP.

**What is lost, none of it in use:** NAPT, several addresses per DNS name, the fallback and per-interface DNS servers, the external DNS resolver, and Espressif's additions to IPv6 (off). When an ARP queue is full lwIP drops the oldest packet, where Espressif refused the newest. NAPT, to share an uplink from the access point, is planned: lwIP's `LWIP_HOOK_IP4_INPUT` and the output function of an interface are free for it.

## Addendum — small reads without lwIP's core lock (2026-12)

After each read lwIP sends its thread the number of bytes taken, to reopen the receive window. An app that reads 256 bytes at a time pays that crossing, about 116 us on the KinCony, at every read. Two ways out were measured or written.

**`LWIP_TCPIP_CORE_LOCKING`, refused.** The caller takes a lock and does the work of lwIP's thread itself. Measured on the KinCony, WiFi joined, reads of 256 bytes:

| | one `recv` | one download | four at once |
| --- | --- | --- | --- |
| lwIP's thread, protected sections on a mutex | 231 us | 197 KB/s | 458 KB/s |
| core locking, protected sections on a mutex | 156 us | 224 KB/s | 601 KB/s |
| lwIP's thread, protected sections critical (above) | 177 us | 219 KB/s | 625 KB/s |

What it costs:

- **A crash.** A fault inside lwIP on an app's task ends the app only, and the lock stays taken: the network is gone until a reboot. A stop cannot do that (each lwIP call is a kernel section, ADR 060), a fault or a stack overflow can.
- **The stack.** The send path, down to the driver, runs on the stack of each app that uses the network, instead of lwIP's one.
- **The priority.** An app of low priority that holds the lock holds up every connection while a busier one has the processor.

**The count kept by the kernel, `drivers/net/lwip_window.c`.** lwIP announces a window to the peer only when a whole segment is free again, so nine of ten messages from small reads change nothing. The bytes are counted beside the socket, and lwIP's thread is told with the read that makes the announcement. Two rules keep the wire identical, the same segments with the same numbers and windows: the count is given to lwIP before it looks at an incoming segment (its input hook), and before a close or a shutdown, which would otherwise reset the connection. It costs 4 bytes per socket. It is off for a peer whose segments are shorter than ours and for a window above four segments, where lwIP also announces in between. lwIP's sources are not edited: three calls between two of its files are redirected by the linker.

**A mailbox keeps one place for the end of a connection.** lwIP posts that message once. Behind a mailbox already full (six segments not read yet, small ones are enough) it is lost, and the reader waits for ever. ESP-IDF's copy of lwIP makes up for it by closing our half of the connection too, so the app can no longer answer a peer that closed only its own; upstream does nothing. `lwip_sys_arch.c` makes each queue one place longer than lwIP asks and gives that place to lwIP's error messages only. It costs 12 bytes per open socket: 4 for the place, and the size kept in each of the two mailboxes lwIP embeds. A listening socket has the place too and does not need it: the end of a connection that waits to be accepted goes to that connection's own mailbox, and a connection for which the accept mailbox has no room is reset, which its peer sees.
