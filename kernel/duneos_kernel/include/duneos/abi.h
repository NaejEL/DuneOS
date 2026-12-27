#pragma once

#include <stdint.h>

/*
 * ABI contract between the DuneOS kernel and applications.
 *
 * DUNEOS_ABI_VERSION must be bumped on any breaking change to:
 *   - duneos_symbol_t layout
 *   - duneos_app_manifest_t layout
 *   - calling convention of any exported kernel symbol
 *   - duneos_api_t layout (see duneos/api.h)
 *
 * The loader rejects apps whose required_abi_version > DUNEOS_ABI_VERSION.
 * v2: added heap_size and wdt_timeout_ms to duneos_app_manifest_t.
 *     Backward compat: apps with required_abi_version=1 run unchanged on v2.
 * v3: duneos_api_t typed dispatch table (duneos/api.h).
 *     Loader injects the table address into __duneos_api_ptr before app_main.
 *     Apps built with libdune.a declare required_abi_version: 3.
 *     Backward compat: apps with required_abi_version<=2 run unchanged on v3
 *     via the legacy per-symbol resolution path in the loader.
 * v4: task.h/supervisor.h return int/-errno per ADR 001 instead of esp_err_t
 *     (Phase 26 / OSAL-01 S3). Binary-compatible — esp_err_t is a typedef for
 *     int, so no struct, slot or calling-convention changes; this is a
 *     contract change only (error returns move from ESP_FAIL/ESP_ERR_* to
 *     -errno). Under the loader's `required_abi_version > kernel` rule, apps
 *     declaring 3 still load on a v4 kernel; all .dap should be rebuilt so
 *     their declared version and -errno handling are current.
 * v5: adds exported symbols duneos_reboot_download / duneos_usb_set_boot_mode
 *     (SPEC-usb-01), present only on native-USB (CONFIG_DUNEOS_DRV_USB_CDC)
 *     boards. Additive and backward-compatible — apps declaring <=4 still load.
 * v6: adds the exported symbol settimeofday, gated by the new permission bit
 *     DUNEOS_PERM_TIME (SETTINGS-06, ADR 053). Additive and backward-compatible
 *     — apps declaring <=5 still load.
 * v7: adds the exported symbols duneos_child_spawn / duneos_child_spawn_piped /
 *     duneos_child_wait / duneos_child_stop (SHELL-SPAWN-01, ADR 059): the shell
 *     runs each command as a foreground child in its own task, the stages of a
 *     pipeline concurrently. Additive and backward-compatible —
 *     apps declaring <=6 still load.
 * v8: poll() is exported on every board and waits on /dev fds as well as
 *     sockets (it was the WiFi-only lwIP poll, behind DUNEOS_PERM_NET); the
 *     symbol needs no permission, like select(). <poll.h> is new. The vfs.h
 *     init and mount functions move from esp_err_t to int/-errno (ADR 001);
 *     none is exported. Additive and backward-compatible: apps declaring <=7
 *     still load, but a poll() caller needs this kernel.
 *
 * v9: the MSG_PEEK, MSG_WAITALL, MSG_OOB and MSG_DONTWAIT values of
 *     <duneos/socket.h> are lwIP's (0x01, 0x02, 0x04, 0x08), not Linux's. An
 *     app built against the old header passes other bits to recv/send.
 *
 * v10: POSIX-03..06 exports (one bump for the series). Added so far: the
 *     pthread_cond_* family, pthread_rwlock_*, pthread_once, pthread_detach,
 *     pthread_mutex_timedlock, sched_yield, sem_timedwait, sem_getvalue,
 *     clock_getres, clock_nanosleep and clock_settime (permission TIME).
 *     pthread_exit, pthread_join, pthread_self, sem_wait, sleep, usleep and
 *     nanosleep keep their names and now complete a pending stop at a safe
 *     point. duneos_api_t is unchanged. POSIX-04 adds kill, pause and
 *     duneos_signal_register (the app-side signal table publishes its
 *     dispatcher through it); getenv, setenv, unsetenv, signal, sigaction,
 *     raise, abort and the sigset functions live in libdune and need no
 *     export. POSIX-03 slice B adds no export either: localtime(_r), mktime,
 *     timegm, strftime, tzset, asctime(_r) and ctime(_r) link into the app
 *     from the libc, reading TZ through libdune's getenv. select, poll, usleep, sleep, nanosleep, clock_nanosleep, the
 *     cond and sem waits, pthread_join and duneos_recv now return EINTR
 *     when a signal handler ran or a stop request was delivered. POSIX-05
 *     adds getpid, getppid, waitpid and duneos_spawn (posix_spawn and
 *     posix_spawnp, their file-action and attribute objects, wait, exit,
 *     _exit and _Exit live in libdune); every launch has a pid and a spawned
 *     child's end reaches its parent as a wait status. The four
 *     duneos_child_* prototypes keep their signatures. POSIX-06 adds
 *     getsockname, getpeername, sendmsg and recvmsg (permission NET, WiFi
 *     builds); getaddrinfo and freeaddrinfo keep their names and signatures
 *     but are kernel wrappers that track the result per app; gai_strerror and
 *     inet_ntoa live in libdune. The values of <duneos/socket.h> change
 *     nowhere: it gains EAI_*, FIONREAD, FIONBIO, MSG_TRUNC, MSG_CTRUNC,
 *     struct iovec and struct msghdr, and the standard header names (sys/socket.h,
 *     netinet/in.h, netinet/tcp.h, arpa/inet.h, netdb.h, sys/uio.h) include it.
 *     A blocking socket call is a stop and signal safe point. Additive
 *     and backward-compatible: apps declaring <=9 still load.
 * v11: duneos_meminfo_t gains psram_total, psram_free and psram_largest at its
 *     end (SMALL-FIXES-01), which `free` prints on a board with PSRAM. The
 *     struct is larger, so an app built against v10 would let the kernel write
 *     past its buffer: apps declaring <=10 and calling duneos_meminfo must be
 *     rebuilt; every in-tree app is.
 * v12: adds the exported symbols duneos_wifi_ap_start, duneos_wifi_ap_stop,
 *     duneos_wifi_ap_status and duneos_wifi_ap_clients (WIFI-AP-01), permission
 *     NET, WiFi builds only: an app starts the board's own WiFi network, with a
 *     DHCP server, and reads its stations. <duneos/wifi.h> gains
 *     duneos_wifi_ap_status_t and duneos_wifi_ap_client_t. Additive and
 *     backward-compatible — apps declaring <=11 still load.
 * v13: the network-interface layer (NET-CORE-01, ADR 079). Adds the exported
 *     symbols getifaddrs, freeifaddrs, if_nametoindex and if_indextoname
 *     (permission NET; always exported, an empty list on a board without
 *     the network layer), the Linux SIOC* interface ioctls on a socket fd with their private DuneOS requests, the structs
 *     struct duneos_ifreq, duneos_ifaddrs, duneos_rtentry and duneos_if_stats
 *     (<duneos/net.h>, layouts frozen), the flag DUNEOS_WIFI_AP_LINK_ONLY of
 *     duneos_wifi_ap_start, and the permission bit DUNEOS_PERM_NET_ADMIN
 *     (1u << 14), checked at call time on every interface-changing ioctl.
 *     Additive and backward-compatible: apps declaring <=12 still load.
 * v14: adds the exported symbol `socket` on every build (permission NET). On a
 *     build without the network layer it returns -1 with errno EAFNOSUPPORT,
 *     so an app that only lists interfaces (ifconfig) loads there and finds
 *     none; with the network layer it is unchanged. Additive and
 *     backward-compatible: apps declaring <=13 still load.
 * v15: adds the exported symbol `getentropy` (no permission bit): up to 256
 *     random bytes from the platform's hardware generator (duneos/hal_random.h)
 *     into a buffer the app may write; -1 with EINVAL above 256 bytes, with
 *     EFAULT for a bad buffer. Additive and backward-compatible: apps declaring
 *     <=14 still load.
 * v16: adds the exported symbol duneos_meminfo_exec_split (NET-RAM-04): the IRAM-only
 *     part of the exec pool that `free` prints apart from the 8-bit part, in a struct
 *     of its own. duneos_meminfo_t keeps its layout. Additive and backward-compatible:
 *     apps declaring <=15 still load.
 * v17: adds the interface ioctl SIOCETHTOOL (0x8946) with ETHTOOL_GLINK, answered on any
 *     registered interface from its carrier, and `ifr_data` (a pointer, offset 16) to
 *     struct ifreq's union without changing its size. The network exports (the socket
 *     rows from `bind` to `inet_pton` and duneos_netif_wait_ip) and the real getifaddrs
 *     family now exist on any build with a network link (Ethernet as well as WiFi), not
 *     on WiFi builds only. /dev/eth0, ETH_GET_MAC, ETH_GET_LINK_STATUS and
 *     duneos_eth_get_info are deprecated, unchanged. Additive and backward-compatible:
 *     apps declaring <=16 still load.
 * v18: adds the exported symbol duneos_child_wait_err (LINUX-01): duneos_child_wait with
 *     the child's fd 2 handed to a sink of its own, so a shell can show a diagnostic
 *     on its console while a `>` captures only fd 1. A foreground child's fd 2 is no
 *     longer the console passthrough: the kernel relays it to its parent. Additive and
 *     backward-compatible: apps declaring <=17 still load.
 * v19: device interfaces follow Linux (LINUX-04, ADR 084). Removed, not aliased:
 *     the GPIOCHIP_SET_DIR/GET_VALUE/SET_VALUE/SET_PULL/SET_IRQ ioctls and gpio_req_t
 *     (replaced by the GPIO v2 uAPI: line request fds, events), /dev/battery0 and
 *     BATTERY_GET_INFO (now /sys/class/power_supply/battery), /dev/backlight0 and
 *     BACKLIGHT_GET/SET (now /sys/class/backlight/backlight0), /dev/klog (now
 *     /dev/kmsg), /dev/ttyUSB0 (now /dev/ttyGS0) and DUNEOS_SIOCGDEFROUTE (now
 *     /proc/net/route). An app that used one is rebuilt against the new headers.
 * v20: commands take their Linux names (LINUX-02). The exported symbol
 *     duneos_supervisor_signal_pid delivers 0, SIGINT, SIGTERM or SIGKILL to any running
 *     app by pid, for `kill` and `killall`. /proc/<pid> now names the pid getpid()
 *     answers, not a position in the slot list. duneos_slot_info_t is unchanged, 76 B for
 *     ever: duneos_supervisor_list_slots fills an array the app owns, so a row that grows
 *     overruns every buffer built against the old layout. An app reads the pid from /proc.
 * v21: duneos_wifi_ap_start() takes a security request in three bit fields of its
 *     `flags` argument (key management, pairwise cipher, PMF: WPA1, WPA2, mixed,
 *     WPA3-SAE, WPA2/SAE transition; TKIP, CCMP, GCMP, GCMP-256), and
 *     duneos_wifi_ap_status_t reports the key management and cipher in two of its
 *     former reserved bytes (NET-SVC-01). Flags of 0 behave as before, the struct
 *     size is unchanged, no symbol is added. Additive and backward-compatible: apps
 *     declaring <=20 still load.
 * v22: adds the permission bit DUNEOS_PERM_POWER (bit 15) for `/dev/power`
 *     (PWR-03, ADR 067): wake locks and deep sleep, four ioctls on a new node.
 *     No export. Additive and backward-compatible: apps declaring <=21 still load.
 * v23: the serial ports take their Linux names: /dev/uart0 and /dev/uart1 are /dev/ttyS0
 *     and /dev/ttyS1, not aliased. The status of an app the kernel ends is 128 + the
 *     signal Linux names (137, 139, 132, 134, 136), no longer 125, 126 or 127. /tmp and
 *     /run have real directories: a file is created only where its directory exists.
 *     An app that opened /dev/uartN is rebuilt.
 *     An app's pthread honours attr->schedparam.sched_priority: the low 8 bits are a
 *     priority, DUNEOS_SCHED_CORE(n) pins the thread to core n (<duneos/thread_place.h>). The
 *     priority is clamped below the WiFi task and the core hint is dropped on a single-core
 *     chip; a thread that asks for neither keeps the default placement. No symbol changes.
 *
 * DUNEOS_VERSION_STRING is the only place the release version is written
 * (`dbt release` reads it here). Its minor number equals DUNEOS_ABI_VERSION;
 * the patch counts releases with no ABI change.
 */
#define DUNEOS_ABI_VERSION      23
#define DUNEOS_VERSION_STRING   "0.23.0"

/* ELF section name where the app embeds its manifest JSON */
#define DUNEOS_MANIFEST_SECTION ".duneos_manifest"

/* Maximum lengths for manifest string fields */
#define DUNEOS_APP_NAME_MAX     64
#define DUNEOS_APP_VERSION_MAX  16

/*
 * In-memory representation of a parsed app manifest.
 * The canonical form is JSON embedded in DUNEOS_MANIFEST_SECTION.
 */
typedef struct {
    char     name[DUNEOS_APP_NAME_MAX];
    char     version[DUNEOS_APP_VERSION_MAX];
    char     arch[32];              /* target ISA, e.g. "xtensa-esp32s3"       */
    uint32_t required_abi_version;
    uint32_t permissions;           /* bitmask — see DUNEOS_PERM_* below */
    uint32_t stack_size;            /* app task stack in bytes; 0 → default */
    uint32_t heap_size;             /* per-app heap in bytes; 0 → global heap */
    uint32_t wdt_timeout_ms;        /* software WDT timeout; 0 → disabled */
} duneos_app_manifest_t;

/* Permission bits — enforced by the loader during symbol resolution, and at
 * call time on the filesystem calls: FS_WRITE on every mutating one (ADR
 * 046), FS_READ on open/stat/opendir, and the device bits on open of the
 * /dev node each one maps to (ADR 047). */
#define DUNEOS_PERM_GPIO        (1u << 0)
#define DUNEOS_PERM_UART        (1u << 1)
#define DUNEOS_PERM_SPI         (1u << 2)
#define DUNEOS_PERM_I2C         (1u << 3)
#define DUNEOS_PERM_NET         (1u << 4)
#define DUNEOS_PERM_FS_READ     (1u << 5)
#define DUNEOS_PERM_FS_WRITE    (1u << 6)
#define DUNEOS_PERM_BATTERY     (1u << 7)
#define DUNEOS_PERM_INPUT       (1u << 8)
#define DUNEOS_PERM_FB          (1u << 9)
#define DUNEOS_PERM_NET_RAW     (1u << 10)  /* raw 802.11 frame injection via /dev/raw80211 */
#define DUNEOS_PERM_AUDIO       (1u << 11)  /* PCM playback via /dev/dsp (ADR 049) */
#define DUNEOS_PERM_TIME        (1u << 12)  /* set the wall clock: settimeofday (ADR 053) */
#define DUNEOS_PERM_FIRMWARE    (1u << 13)  /* read and update companion chip firmware via /dev/companion<N> (ADR 076) */
#define DUNEOS_PERM_NET_ADMIN   (1u << 14)  /* change interface addressing, routes and DHCP servers: the SIOC* writes (ADR 079) */
#define DUNEOS_PERM_POWER       (1u << 15)  /* open /dev/power: wake locks and deep sleep (ADR 067) */

/*
 * One entry in the kernel export symbol table.
 *
 * required_perm: if non-zero, the loader refuses to resolve this symbol
 * unless the app's manifest permissions bitmask includes all required bits.
 * That check never sees a symbol an app defines itself, which is every libdune
 * filesystem call, and one "open" symbol serves reads and writes: FS_WRITE is
 * therefore also checked at call time, by the kernel's open, unlink, rename,
 * mkdir and rmdir wrappers (PERM-01, ADR 046).
 *
 * This is NOT a CPU-level syscall table — there is no privilege separation
 * on Xtensa without an MMU. It is simply a table of function pointers.
 */
typedef struct {
    const char *name;
    void       *ptr;
    uint32_t    required_perm;  /* 0 = always allowed */
} duneos_symbol_t;

/* Retrieve the kernel export table (NULL-terminated array) */
const duneos_symbol_t *duneos_symbol_table_get(void);

/*
 * Opaque handle to a loaded app.  Defined in duneos_loader; declared here so
 * supervisor.h (in duneos_kernel) can reference it without depending on loader.
 */
struct duneos_app;
typedef struct duneos_app duneos_app_t;
