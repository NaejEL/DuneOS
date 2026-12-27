# The ABI

The DuneOS ABI is the contract between the kernel and the apps it loads. It is
defined in `kernel/duneos_kernel/include/duneos/abi.h` (plus the typed dispatch
table in `api.h`), and it is **versioned**.

## The symbol table

The kernel exposes its exported functions as a NULL-terminated array of
`duneos_symbol_t`, retrieved with:

```c
const duneos_symbol_t *duneos_symbol_table_get(void);
```

The table is built in `kernel/duneos_kernel/src/symbols.c`. Each entry names a
function, points at it, and optionally carries a `required_perm` bitmask:

```c
typedef struct {
    const char *name;
    void       *ptr;
    uint32_t    required_perm;  /* 0 = always allowed */
} duneos_symbol_t;
```

When the loader relocates an app, every symbol the app imports but does not
define itself is looked up by name in this table. If a matching entry has a
non-zero `required_perm`, the loader refuses to bind it unless the app's
manifest `permissions` include all the required bits — see
[Kernel / userspace boundary](kernel-userspace-boundary.md#permissions).

A name with no entry at all makes the load fail with `-ENOENT`, and a `SYM_P`
name whose permission bit the manifest lacks makes it fail with `-EACCES`
(the loader never relocates a call to address 0): the loader logs every offending name, frees what it allocated and
refuses the image. `dbt build` runs the same check against the `SYM(...)` /
`SYM_P(...)` rows of `symbols.c` and the manifest `permissions`
(`tools/dbt/symcheck.py`), so both show up at build time. Weak
undefined symbols are not counted; they resolve to 0 as the ELF rule says
(`apps/system/bin/reboot` and `apps/system/bin/usbmode` import
`duneos_reboot_download` / `duneos_usb_set_boot_mode` weakly for boards without
USB CDC). Appending an entry is not an ABI break; the table is
resolved by name.

Two things are deliberately **not** in the table:

- `printf` — exporting the kernel's would bypass the VFS, and apps cannot call
  it today (the POSIX conformance page lists it `absent`). Apps use `write()`,
  libdune's `dprintf` and the exported `snprintf` family.
- `vTaskDelay` — apps use `nanosleep()`/`usleep()`. FreeRTOS is an
  implementation detail, not part of the ABI.

## Pure libc in the app

The table holds what touches kernel state. A function that keeps none (the
rest of `string.h` and `strings.h`, `qsort`, `bsearch`, the `div` and `abs`
families, `ctype.h`, the float and double functions of `math.h`, and the compiler's integer and soft-float helpers such as
`__ashldi3`) is not exported: `dbt build` links it into the app from the
app libc and the toolchain's `libgcc.a`, taking only the archive members the
app imports. The app libc is PicoLibc, pinned at `third_party/picolibc` and
built by `dbt` without thread-local storage, with `errno` reached through
`__errno()`, the same function the kernel answers per task. The kernel keeps
the SDK's own PicoLibc; the two never link together, so the layouts that cross
the table are kept equal by `dbt libc-layout`. `tools/dbt/libc_pure.yaml`
lists the names allowed. On a RISC-V cpu with single-precision hardware and no
double (the ESP32-P4) the app libc is built for `-mabi=ilp32f` and its `*f`
functions use PicoLibc's single-precision code, so `sinf` and the rest run on the FPU.

Three rules decide what that list can hold:

- **No TLS.** An app has no thread-local block, so no archive member that
  carries one is linked in, and `dbt build` refuses an app whose image does.
  The app libc is built without TLS: `errno` is a call to `__errno()`, so
  `strtod`, `strtof`, `atof`, `strtoimax`, `strtoumax` and `strerror_r` link.
  Their former thread-local state (the `strtok` pointer, the `rand` seed) is
  an ordinary global of the app, shared by its threads. `libdune` still
  defines `strtoll`, `strtoull`, `atol`, `atoll`, `strtok`, `rand`, `srand`,
  `strdup` and `strndup`. Time conversion (`mktime`, `strftime`,
  `localtime_r`) stays missing until time zones have an answer.
- **An exported name is never linked in.** `memcpy`, `strlen`, `snprintf` and
  the other pure functions already in the table keep resolving to the kernel.
  An app does not carry a second copy, and an app that builds today links the
  same bytes. The `snprintf` family and `sscanf` would add 6 to 8 KiB to every
  app that calls them.
- **Kernel state stays exported.** Files, memory, time, threads and sockets
  are not in the list. An import neither the table nor the list covers is a
  real gap, and `dbt build` and the loader refuse the app as before.

Each app that uses these functions carries its own copy, with one set of
sections per function; that is the price of not growing the table.

## The typed dispatch table

Since ABI v3, apps built against `libdune.a` do not resolve every kernel
function as an individual symbol. Instead the loader injects the address of a
single typed dispatch table (`duneos_api_t`, in `api.h`) into the app's
`__duneos_api_ptr` before calling `app_main()`, and `libdune` calls through it.

A subtlety worth knowing when you touch `libdune`: `__duneos_api_ptr` must live
in `.data`, not `.bss`. `libdune_ptr.c` initialises it explicitly to a non-NULL
expression for exactly this reason — a `.bss` symbol would be `SHN_COMMON`, and
the loader's scan for defined symbols skips those.

## Versioning: `DUNEOS_ABI_VERSION`

The current version is defined at the top of `abi.h`:

```c
#define DUNEOS_ABI_VERSION      23
#define DUNEOS_VERSION_STRING   "0.23.0"
```

The release version follows the ABI: the **minor** number of
`DUNEOS_VERSION_STRING` equals `DUNEOS_ABI_VERSION`, and the patch counts
releases with no ABI change ([Releasing](release.md)).

> Always read the live value from `abi.h` rather than trusting a number quoted
> elsewhere — the README and older notes can lag. At the time this page was
> written the version is **11**.

The loader's compatibility rule is simple: it **rejects an app whose
`required_abi_version` is greater than the kernel's `DUNEOS_ABI_VERSION`**. An
app declaring an equal or lower version loads. This makes additive changes
backward-compatible: a new, higher kernel version still runs older apps.

The history recorded in `abi.h` shows what each bump meant:

- **v2** — added `heap_size` and `wdt_timeout_ms` to the manifest.
- **v3** — the typed `duneos_api_t` dispatch table; apps built with `libdune.a`
  declare `required_abi_version: 3`.
- **v4** — `task.h` and `supervisor.h` return `int`/`-errno` per
  [ADR 001](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/001-error-model.md)
  (the OSAL work). This is binary-compatible — `esp_err_t` is a typedef for
  `int`, so no layout or calling-convention changed; it is a *contract* change,
  moving error returns from `ESP_FAIL`/`ESP_ERR_*` to `-errno`.
- **v5** — adds the exported symbols `duneos_reboot_download` and
  `duneos_usb_set_boot_mode`, present only on native-USB boards. Additive and
  backward-compatible.
- **v6** — adds the exported symbol `settimeofday` and the permission bit
  `DUNEOS_PERM_TIME` (`1u << 12`), for setting the wall clock ([ADR 053](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/053-wall-clock-sntp-in-userspace.md)).
  Additive and backward-compatible.
- **v7** — adds the exported symbols `duneos_child_spawn`,
  `duneos_child_spawn_piped`, `duneos_child_wait` and `duneos_child_stop`
  ([ADR 059](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/059-shell-spawn-and-wait.md)):
  the shell runs each command as a foreground child in its own task, and the
  stages of a pipeline run concurrently. Additive and backward-compatible: apps
  declaring 6 or less still load.
- **v8** — `poll()` is exported on every board and waits on `/dev` fds as well
  as sockets; it was the WiFi-only lwIP `poll`, behind the NET permission, and
  now needs no permission, like `select()`. `<poll.h>` is new. Additive and
  backward-compatible: apps declaring 7 or less still load, but an app that
  calls `poll()` needs a v8 kernel.
- **v9** — the `MSG_PEEK`, `MSG_WAITALL`, `MSG_OOB` and `MSG_DONTWAIT` values of
  `<duneos/socket.h>` are lwIP's (`0x01`, `0x02`, `0x04`, `0x08`) instead of
  Linux's. An app built before and passing one of them to `recv`/`send` must be
  rebuilt; apps that pass no `MSG_*` flag are unaffected.
- **v10** — adds the exported symbols `pthread_cond_init`, `_destroy`, `_signal`,
  `_broadcast`, `_wait` and `_timedwait`, the nine `pthread_rwlock_*` calls,
  `pthread_once`, `pthread_detach`, `pthread_mutex_timedlock`, `sched_yield`,
  `sem_timedwait`, `sem_getvalue`, `clock_getres`, `clock_nanosleep` and
  `clock_settime` (permission `TIME`). `pthread_join`, `pthread_exit`,
  `pthread_self`, `sem_wait`, `sleep`, `usleep` and `nanosleep` keep their names
  and complete a pending stop at a safe point. `duneos_api_t` is unchanged:
  `tests/host/test_api_layout.c` pins the offset of every member. Additive and
  backward-compatible: apps declaring 9 or less still load, but an app that
  calls one of the new functions needs a v10 kernel. Also adds `kill`, `pause`
  and `duneos_signal_register`, and `getpid`, `getppid`, `waitpid` and
  `duneos_spawn` (what `posix_spawn`, `posix_spawnp`, `wait` and the
  file-action and attribute objects call; they, with `exit`, `_exit` and
  `_Exit`, live in libdune). A spawned child's end reaches its parent as a
  wait status. `getenv`, `setenv`, `signal`, `sigaction` and
  the rest of the environment and signal calls live in libdune and add no
  export. The calendar names (`localtime`, `mktime`, `strftime` and the
  rest) link into the app from the libc and add none either. `select`, `poll`, the sleeps, the cond and sem waits, `pthread_join`
  and `duneos_recv` return `EINTR` when a signal handler ran. Also adds
  `getsockname`, `getpeername`, `sendmsg` and `recvmsg` (permission `NET`, on
  boards with WiFi). `getaddrinfo` and `freeaddrinfo` keep their names and
  signatures but are the kernel's own wrappers, which release a list its app
  never freed. `gai_strerror` and `inet_ntoa` live in libdune. `<duneos/socket.h>`
  changes no existing value and gains `EAI_*`, `FIONREAD`, `FIONBIO`, `MSG_TRUNC`,
  `MSG_CTRUNC`, `struct iovec` and `struct msghdr`; `<sys/socket.h>`,
  `<netinet/in.h>`, `<netinet/tcp.h>`, `<arpa/inet.h>`, `<netdb.h>` and
  `<sys/uio.h>` include it. `recv`, `send`, `accept`, `connect` and their
  siblings return `EINTR` at a safe point. Later POSIX work
  adds to this entry; the version is bumped once for the series.
- **v11** — `duneos_meminfo_t` gains `psram_total`, `psram_free` and
  `psram_largest` at its end: the external heap on a board with PSRAM, all zero
  on one without. The struct is larger, so an app built against v10 that calls
  `duneos_meminfo` would let the kernel write past its buffer and must be
  rebuilt. `/proc/meminfo` reports them (`ExtTotal`, `ExtFree`).
- **v12** — adds the exported symbols `duneos_wifi_ap_start`,
  `duneos_wifi_ap_stop`, `duneos_wifi_ap_status` and `duneos_wifi_ap_clients`
  (permission `NET`, WiFi builds only): an app starts the board's own WiFi
  network, with a DHCP server, and reads its stations. `<duneos/wifi.h>` gains
  `duneos_wifi_ap_status_t` and `duneos_wifi_ap_client_t`. Additive and
  backward-compatible: an app that declares v11 or lower still loads.
- **v13** — network interfaces
  ([ADR 079](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/079-network-interfaces-netdev-layer.md)).
  Adds the exported symbols `getifaddrs`, `freeifaddrs`, `if_nametoindex` and
  `if_indextoname` (permission `NET`), the permission bit `DUNEOS_PERM_NET_ADMIN`
  (`1u << 14`, checked at call time, for changing an interface, a route or a
  DHCP server) and the interface ioctls on any socket
  descriptor: Linux's `SIOCGIFFLAGS`, `SIOCSIFFLAGS` (`IFF_UP` up or down, `NET_ADMIN`; `EPERM` on `lo`, `EOPNOTSUPP` where the link has no administrative state),
  `SIOCGIFADDR`, `SIOCSIFADDR`, `SIOCGIFNETMASK`, `SIOCSIFNETMASK`,
  `SIOCGIFMTU`, `SIOCGIFHWADDR`, `SIOCGIFINDEX`, `SIOCGIFMETRIC`,
  `SIOCSIFMETRIC`, `SIOCADDRT`, `SIOCDELRT`, and DuneOS's own `SIOCDEVPRIVATE + 0..5` (address
  method, DHCP server start and stop, lease, default route). `<duneos/net.h>` gains
  `struct duneos_ifreq` (32 bytes), `duneos_ifaddrs` (28), `duneos_rtentry` (84)
  and `duneos_if_stats` (32); the layouts are frozen at compile time.
  `duneos_wifi_ap_start` accepts the flag `DUNEOS_WIFI_AP_LINK_ONLY`. Additive:
  an app that declares v12 or lower still loads.
- **v14** — `socket` is exported on every build (permission `NET`). Without the
  network layer it returns -1 with `errno` set to `EAFNOSUPPORT`, so an app that
  only lists interfaces (`ifconfig`) loads on a board with no WiFi and finds
  none; with the network layer nothing changes. Additive: an app that declares
  v13 or lower still loads.
- **v15** — `getentropy(buf, len)` is exported with no permission bit: up to 256
  random bytes from the platform's hardware generator, `-1` with `EINVAL` above
  that and with `EFAULT` for a buffer the app may not write. Additive: an app
  that declares v14 or lower still loads.
- **v16** — adds the exported symbol `duneos_meminfo_exec_split`, which fills a
  `duneos_exec_split_t` (`iram_size`, `iram_used`): the part of the exec pool that
  sits in the plain ESP32's IRAM-only memory, zero on every other chip. `/proc/meminfo`
  reports the two parts of the pool separately from it. `duneos_meminfo_t` keeps
  its layout. Additive: an app that declares v15 or lower still loads.
- **v17** — the interface ioctl `SIOCETHTOOL` (`0x8946`) with `ETHTOOL_GLINK` answers
  on any registered interface from its carrier, and `struct ifreq` gains `ifr_data`
  (a pointer at offset 16) in its union without changing its size. The socket
  exports (`bind` to `inet_pton`), `duneos_netif_wait_ip` and the real `getifaddrs`
  family are present on any build with a network link, wired or WiFi, instead of on
  WiFi builds only. `/dev/eth0`, `ETH_GET_MAC`, `ETH_GET_LINK_STATUS` and
  `duneos_eth_get_info` are deprecated and unchanged. Additive: an app that declares
  v16 or lower still loads.
- **v18** — adds the exported symbol `duneos_child_wait_err`: `duneos_child_wait` with
  a second sink for what the child wrote to fd 2, so a shell shows a diagnostic on its
  console while `>` captures only fd 1 (with no second sink it behaves as
  `duneos_child_wait`). A foreground child's fd 2 is now relayed to its parent
  instead of reaching the console passthrough. Additive: an app that declares v17 or
  lower still loads.
- **v19** — the device interfaces follow Linux, and the old ones are removed
  with no alias: the GPIO chip ioctls give way to the GPIO v2 uAPI (a line
  request is a file descriptor), `/dev/battery0` and `/dev/backlight0` to the
  attribute files `/sys/class/power_supply/battery/` and
  `/sys/class/backlight/backlight0/`, `/dev/klog` to `/dev/kmsg`,
  `/dev/ttyUSB0` to `/dev/ttyGS0`, and the default-route ioctl to
  `/proc/net/route`. An app that used one is rebuilt against the new headers; reading
  the battery, backlight or route files needs only `FS_READ`.
- **v20** — adds the exported symbol `duneos_supervisor_signal_pid`, which delivers signal 0,
  `SIGINT`, `SIGTERM` or `SIGKILL` to any running app by pid, so `kill` and `killall`
  reach an app the caller did not start. `/proc/<pid>` names the pid `getpid()` answers.
  `duneos_slot_info_t` does not change: `duneos_supervisor_list_slots` fills an array the
  app allocates, so the 76 B row (name at 0, `active` at 64, `restart_policy` at 68,
  `restart_count` at 72) is frozen. The pid of a running app is in `/proc`, not in that row.
- **v21** — `duneos_wifi_ap_start()` takes a security request in three bit fields of its
  `flags` argument: key management (WPA, WPA2, WPA/WPA2 mixed, WPA3-SAE, WPA2/SAE
  transition), pairwise cipher (TKIP, CCMP, TKIP+CCMP, GCMP, GCMP-256) and protected
  management frames. `duneos_wifi_ap_status_t` reports the key management and cipher in two
  of its former reserved bytes, so its size is unchanged. Flags of 0 behave as before and no
  symbol is added. Additive: an app that declares v20 or lower still loads. See
  [Serving the network from an app](serving-the-network.md).
- **v22** — adds the permission bit `POWER` (bit 15, value 32768) for the new
  `/dev/power` node (wake locks and deep sleep, four ioctls). No export is added.
  Additive: an app that declares v21 or lower still loads.
- **v23** — the serial ports take their Linux names, with no alias: `/dev/uart0` and
  `/dev/uart1` are `/dev/ttyS0` and `/dev/ttyS1`. An app the kernel ends reports 128 plus the
  signal Linux names: 137 (the app watchdog), 139, 132, 134 or 136 (a fault), no longer 125,
  126 or 127. `/tmp` and `/run` have real directories: `mkdir` makes one, and a file is only
  created where its directory exists. An app that opened `/dev/uartN` is rebuilt.
  An app's pthread honours `attr->schedparam.sched_priority`: the low 8 bits are a
  priority and `DUNEOS_SCHED_CORE(n)` pins the thread to core `n` (`<duneos/thread_place.h>`).
  The priority is clamped below the WiFi task and the core hint is dropped on a single-core
  chip; a thread that asks for neither keeps the default placement. No symbol changes.

## ioctls on existing nodes

Adding an ioctl command to a device node that already exists changes neither a
struct layout nor an exported symbol, so it does not bump `DUNEOS_ABI_VERSION`
(precedent: `INPUT_GET_TOPOLOGY`, [ADR 042](https://github.com/NaejEL/DuneOS/blob/main/docs/adr/042-input-intents-in-the-sdk.md)).
The screen-off timeout, for example, is read and set with two commands on
`/dev/input/event0`, gated by the INPUT permission bit:

| Command | Value | Argument |
| --- | --- | --- |
| `INPUT_GET_SCREEN_OFF_S` | `0x03` | `uint32_t *`: current screen-off timeout in seconds |
| `INPUT_SET_SCREEN_OFF_S` | `0x04` | `const uint32_t *`: new timeout, 0 disables, max 86400; restarts the countdown |

Both fail with `ENOTTY` on a board whose `board.yaml` has no `power:` key.

The addressable strip node `/dev/ledstrip<N>` has had one command since it
shipped; the ring around the encoder adds three, with fixed-size argument
structs that `_Static_assert` pins in `<duneos/ledstrip.h>`. They work on
either kind of descriptor, a read-only open included, and are gated by the GPIO
permission bit like `LEDSTRIP_GET_INFO`:

| Command | Value | Argument |
| --- | --- | --- |
| `LEDSTRIP_SET_TRIGGER` | `0x02` | `const duneos_ledstrip_trigger_t *` (156 B): mode (none, comet, wheel, gauge, rainbow, ambient), ambient effect, speed, intensity, peak level and the palette, named by `pal_src` / `pal_arg` (a raw 16-entry linear palette, a built-in, a system theme's row of the kernel's table, or `stops`, 2 to 12 sRGB colours the kernel turns into a gradient); `ENOTSUP` for a mode other than none on a strip with no ring, `EINVAL` for an unknown mode, effect or palette, `EFAULT` for a bad pointer; restarts the ring from its reference position |
| `LEDSTRIP_GET_TRIGGER` | `0x03` | `duneos_ledstrip_trigger_t *`: the policy in force (the palette as a raw 16-entry one), plus the read-only `frames` counter (frames the trigger has sent since boot) and `claimed` flag |
| `LEDSTRIP_GET_FRAME` | `0x04` | `duneos_ledstrip_frame_t *` (64 B): the last frame sent by anyone, R,G,B per pixel after the board's limits, where its time went (`emit_us`, `queue_us`, `wait_us`), what the ring trigger took to draw it (`render_us`, 0 for an app's frame) and the clock it was built at (`at_ms`) |

## When to bump

`DUNEOS_ABI_VERSION` must be bumped on any **breaking** change to:

- the `duneos_symbol_t` layout,
- the `duneos_app_manifest_t` layout,
- the calling convention of any exported kernel symbol,
- the `duneos_api_t` layout.

`duneos_slot_info_t` is declared once, in `<duneos/slot_info.h>`, which `supervisor.h`,
`libdune.h` and the shells include.

A struct the kernel fills in memory the app owns, such as that row, is stricter: its
size is fixed for ever, because every app built earlier sizes its array with the old
one and the kernel writes past the end of it. New information goes in a new export with
its own row type and a size argument, or in `/proc`. An app never declares its own
copy of such a struct: it includes `<duneos/libdune.h>` (or `<duneos/slot_info.h>`
directly, as the shells do).
