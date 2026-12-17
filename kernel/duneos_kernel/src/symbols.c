#include "duneos/abi.h"
#include "duneos/supervisor.h"
#include "duneos/meminfo.h"
#include "duneos/vfs.h"
#include "duneos/vfs_posix.h"
#include "duneos/settime.h"
#include "duneos/sd_admin.h"

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "duneos/bin_args.h"
#include <stdarg.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <pthread.h>
#include <semaphore.h>
#include <sys/select.h>

#include "duneos/task.h"
#include "esp_system.h"

#ifdef CONFIG_DUNEOS_DRV_WIFI
#include "duneos/wifi.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/inet.h"
#include "duneos/vfs_socket.h"
#endif

#include "duneos/net.h"   /* duneos_net_info_t + the eth/wifi info getters */
#include "duneos/vfs_poll.h"   /* after the lwip headers: lwIP's pollfd wins */
#include <errno.h>

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
/* SPEC-usb-01 — defined in src/drivers/usb/drv_usb.c under the same guard. */
void duneos_reboot_download(void);
void duneos_usb_set_boot_mode(int mode);
#endif

/* When a transport's driver is absent, still provide its info getter as an
 * -ENODEV stub so net tools (ifconfig) resolve their symbols and load on any
 * board, then report that interface as down. */
#ifndef CONFIG_DUNEOS_DRV_ETH
int duneos_eth_get_info(duneos_net_info_t *info) { (void)info; return -ENODEV; }
#endif
#ifndef CONFIG_DUNEOS_DRV_WIFI
int duneos_wifi_get_info(duneos_net_info_t *info);
int duneos_wifi_get_info(duneos_net_info_t *info) { (void)info; return -ENODEV; }
#endif

/*
 * Kernel export symbol table — the ABI contract between DuneOS and apps.
 *
 * Rules:
 *  - Export POSIX primitives, not implementation details.
 *  - No FreeRTOS symbols — apps must stay RTOS-agnostic.
 *  - No printf: the kernel's own would bypass the VFS; apps use write()/dprintf.
 *  - Use required_perm to gate access to sensitive operations.
 *
 * SYM(name, ptr)         — always allowed (required_perm = 0)
 * SYM_P(name, ptr, perm) — requires perm bits in app manifest
 *
 * Adding a symbol is backwards-compatible.
 * Removing or renaming requires a DUNEOS_ABI_VERSION bump.
 */

#define SYM(n, p)         { (n), (void *)(p), 0 }
#define SYM_P(n, p, perm) { (n), (void *)(p), (perm) }

extern int *__errno(void);   /* libc errno accessor — needed by any code that uses errno */

/* GCC soft-float / 64-bit runtime support — Xtensa has no 64-bit divide hw */
typedef long long          s_di_t;
typedef unsigned long long u_di_t;
extern s_di_t __divdi3(s_di_t, s_di_t);
extern s_di_t __moddi3(s_di_t, s_di_t);
extern u_di_t __udivdi3(u_di_t, u_di_t);
extern u_di_t __umoddi3(u_di_t, u_di_t);

/* duneos_exit is defined in supervisor.c and declared in supervisor.h */

/* nanosleep is not in the ESP-IDF libc — bridge via usleep */
/* TWDT-01: select, the sleeps and duneos_recv are the safe points where a
 * pending stop completes (ADR 060): the app leaves through its normal exit
 * path holding no driver lock, instead of being deleted wherever it is. */
int duneos_select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    duneos_supervisor_stop_point();
    int rc = select(nfds, r, w, e, tv);
    duneos_supervisor_stop_point();
    return rc;
}

int duneos_usleep(useconds_t us)
{
    duneos_supervisor_stop_point();
    int rc = usleep(us);
    duneos_supervisor_stop_point();
    return rc;
}

unsigned int duneos_sleep(unsigned int s)
{
    duneos_supervisor_stop_point();
    unsigned int rc = sleep(s);
    duneos_supervisor_stop_point();
    return rc;
}

int duneos_nanosleep(const struct timespec *req, struct timespec *rem)
{
    if (!req) { errno = EFAULT; return -1; }
    uint64_t us = (uint64_t)req->tv_sec * 1000000ULL + req->tv_nsec / 1000;
    if (us > 0) duneos_usleep((useconds_t)us);
    if (rem) { rem->tv_sec = 0; rem->tv_nsec = 0; }
    return 0;
}

/* dprintf is absent from PicoLibc — implement via vsnprintf + write */
static int duneos_dprintf(int fd, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(fd, buf, (size_t)n);
    return n;
}

/* open/close wrappers — track fds per app slot so the supervisor can close
 * anything a dying app left open (backlog: "Device fd pool leak on app
 * exit"). open() is variadic; mode is only read when O_CREAT asks for it,
 * mirroring the libc. */
static int duneos_open(const char *path, int flags, ...)
{
    /* One "open" symbol serves reads, writes and device nodes, so the bits are
     * checked here, at call time, rather than at symbol resolution (ADR 046,
     * ADR 047). */
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_OPEN, path, flags) < 0) {
        errno = EACCES;
        return -1;
    }
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = va_arg(ap, int);
        va_end(ap);
    }
    char child_args[sizeof(DUNEOS_EXEC_ARGS_PATH) + 12];
    path = duneos_supervisor_child_args_open(path, child_args, sizeof(child_args));
    int held = sd_admin_hold(path);
    if (held < 0) {
        errno = -held;
        return -1;
    }
    if (held > 0) duneos_supervisor_io_enter();
    int fd = open(path, flags, mode);
    int oe = errno;
    int rc = sd_admin_fd_bind(held, fd);
    if (rc < 0) {
        close(fd);
        if (held > 0) duneos_supervisor_io_leave();
        errno = -rc;
        return -1;
    }
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    if (held > 0) duneos_supervisor_io_leave();
    errno = oe;
    return fd;
}

/* stat and opendir: the same call-time check as libdune's path (ADR 047). */
static int duneos_stat(const char *path, struct stat *st)
{
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_STAT, path, 0) < 0) {
        errno = EACCES;
        return -1;
    }
    return stat(path, st);
}

static DIR *duneos_opendir(const char *path)
{
    if (duneos_supervisor_fs_permit(DUNEOS_FS_OP_OPENDIR, path, 0) < 0) {
        errno = EACCES;
        return NULL;
    }
    int held = sd_admin_hold(path);
    if (held < 0) {
        errno = -held;
        return NULL;
    }
    DIR *d = opendir(path);
    if (sd_admin_dir_bind(held, d) < 0) {
        closedir(d);
        errno = EMFILE;
        return NULL;
    }
    return d;
}

static int duneos_closedir(DIR *d)
{
    int counted = sd_admin_dir_unbind(d);
    int r = closedir(d);
    sd_admin_release(counted);
    return r;
}

static int duneos_close(int fd)
{
    duneos_supervisor_untrack_fd(fd);
    int counted = sd_admin_fd_unbind(fd);
    if (counted) duneos_supervisor_io_enter();
    int r = close(fd);
    int e = errno;
    sd_admin_release(counted);
    if (counted) duneos_supervisor_io_leave();
    errno = e;
    return r;
}

/* dup/dup2 are static inline in the ESP-IDF libc — cannot take their address */
static int duneos_dup(int fd)
{
    int nfd = fcntl(fd, F_DUPFD, 0);
    if (nfd >= 0) {
        if (sd_admin_fd_dup(fd, nfd) < 0) {
            close(nfd);
            errno = EMFILE;
            return -1;
        }
        duneos_supervisor_track_fd(nfd);
    }
    return nfd;
}
static int duneos_dup2(int fd, int newfd)
{
    if (fd == newfd) return newfd;
    duneos_supervisor_untrack_fd(newfd);
    int counted = sd_admin_fd_unbind(newfd);
    close(newfd);
    sd_admin_release(counted);
    int nfd = fcntl(fd, F_DUPFD, newfd);
    if (nfd >= 0) {
        if (sd_admin_fd_dup(fd, nfd) < 0) {
            close(nfd);
            errno = EMFILE;
            return -1;
        }
        duneos_supervisor_track_fd(nfd);
    }
    return nfd;
}

/* loader.c (duneos_loader component) — forward-declared to avoid circular include */
int       duneos_loader_load(const char *path, duneos_app_t **out_app);
int       duneos_loader_run(duneos_app_t *app);
esp_err_t duneos_loader_run_captured(duneos_app_t *app, char **out_buf, size_t *out_len);
typedef void (*duneos_shell_sink_fn)(const char *data, int len, void *ctx);
esp_err_t duneos_loader_run_captured_streamed(duneos_app_t *app,
                                              duneos_shell_sink_fn sink, void *ctx);
int       duneos_loader_get_captured_exit_code(void);
void      duneos_loader_unload(duneos_app_t *app);
const duneos_app_manifest_t *duneos_loader_get_manifest(const duneos_app_t *app);

#ifdef CONFIG_DUNEOS_DRV_WIFI
/* Socket creators return native fds — track them like open() so the
 * supervisor reclaims sockets a dying app left behind. close() (routed
 * through duneos_close) untracks them. */
static int duneos_socket(int domain, int type, int protocol)
{
    int fd = duneos_sock_socket(domain, type, protocol);
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    return fd;
}

static int duneos_accept(int s, struct sockaddr *addr, socklen_t *addrlen)
{
    int fd = duneos_sock_accept(s, addr, addrlen);
    if (fd >= 0) duneos_supervisor_track_fd(fd);
    return fd;
}
#endif /* CONFIG_DUNEOS_DRV_WIFI */

/* A blocking read of a /dev node waits where a stop request can wake it and
 * returns -1/EINTR; the stop completes here, like the select wrapper's (ADR 060). */
ssize_t duneos_read_safe_point(int fd, void *buf, size_t len)
{
    ssize_t r = read(fd, buf, len);
    if (r < 0 && errno == EINTR) duneos_supervisor_stop_point();
    return r;
}

/* Phase 20/22 — syscall wrappers with pointer validation */
static ssize_t duneos_read(int fd, void *buf, size_t len)
{
    if (!duneos_supervisor_check_app_writable_ptr(buf, len)) { errno = EFAULT; return -1; }
    if (!sd_admin_fd_on_sd(fd)) return duneos_read_safe_point(fd, buf, len);
    duneos_supervisor_io_enter();
    ssize_t r = read(fd, buf, len);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static ssize_t duneos_write(int fd, const void *buf, size_t len)
{
    if (!duneos_supervisor_check_user_ptr(buf, len)) { errno = EFAULT; return -1; }
    if (!sd_admin_fd_on_sd(fd)) return write(fd, buf, len);
    duneos_supervisor_io_enter();
    ssize_t r = write(fd, buf, len);
    int e = errno;
    duneos_supervisor_io_leave();
    errno = e;
    return r;
}

static bool settime_ptr_ok(const void *p, size_t len)
{
    return duneos_supervisor_check_user_ptr(p, len);
}

static int settime_set(const struct timeval *tv)
{
    return settimeofday(tv, NULL);
}

static int duneos_settimeofday(const struct timeval *tv, const void *tz)
{
    return duneos_settime_apply(tv, tz, settime_ptr_ok, settime_set);
}

static const duneos_symbol_t s_symbol_table[] = {

    /* ------------------------------------------------------------------ */
    /* POSIX — file I/O                                                    */
    /* ------------------------------------------------------------------ */
    SYM("open",         duneos_open    ),
    SYM("close",        duneos_close   ),
    SYM("read",         duneos_read    ),
    SYM("write",        duneos_write   ),
    SYM("lseek",        duneos_lseek),
    SYM("fstat",        duneos_fstat),
    SYM("stat",         duneos_stat),
    /* The native VFS select: waits on /dev and /tmp fds on its own queues (S2),
     * and on sockets through the esp_vfs passthrough (until S3), one kind per
     * call. No NET permission needed for device I/O. */
    SYM("select",       duneos_select    ),
    /* select() with a pollfd array: the same waits and the same one-kind-per-call
     * rule; needs no NET permission. */
    SYM("poll",         duneos_poll      ),
    SYM_P("unlink",     duneos_unlink, DUNEOS_PERM_FS_WRITE),
    SYM_P("rename",     duneos_rename, DUNEOS_PERM_FS_WRITE),
    SYM("dup",          duneos_dup ),
    SYM("dup2",         duneos_dup2),
    SYM("fcntl",        duneos_fcntl),
    SYM("dprintf",      duneos_dprintf),
    SYM("ioctl",        duneos_ioctl),

    /* ------------------------------------------------------------------ */
    /* POSIX — directory                                                   */
    /* ------------------------------------------------------------------ */
    SYM_P("opendir",    duneos_opendir, DUNEOS_PERM_FS_READ),
    SYM_P("readdir",    duneos_readdir, DUNEOS_PERM_FS_READ),
    SYM("closedir",     duneos_closedir),
    SYM_P("mkdir",      duneos_mkdir, DUNEOS_PERM_FS_WRITE),
    SYM_P("rmdir",      duneos_rmdir, DUNEOS_PERM_FS_WRITE),

    /* ------------------------------------------------------------------ */
    /* POSIX — memory (per-app heap when configured, global heap fallback) */
    /* ------------------------------------------------------------------ */
    SYM("malloc",       duneos_supervisor_app_malloc  ),
    SYM("free",         duneos_supervisor_app_free    ),
    SYM("realloc",      duneos_supervisor_app_realloc ),
    SYM("calloc",       duneos_supervisor_app_calloc  ),

    /* ------------------------------------------------------------------ */
    /* POSIX — threads & synchronisation                                   */
    /* ------------------------------------------------------------------ */
    SYM("pthread_create",           pthread_create           ),
    SYM("pthread_join",             pthread_join             ),
    SYM("pthread_exit",             pthread_exit             ),
    SYM("pthread_self",             pthread_self             ),
    SYM("pthread_mutex_init",       pthread_mutex_init       ),
    SYM("pthread_mutex_destroy",    pthread_mutex_destroy    ),
    SYM("pthread_mutex_lock",       pthread_mutex_lock       ),
    SYM("pthread_mutex_trylock",    pthread_mutex_trylock    ),
    SYM("pthread_mutex_unlock",     pthread_mutex_unlock     ),
    SYM("sem_init",                 sem_init                 ),
    SYM("sem_destroy",              sem_destroy              ),
    SYM("sem_wait",                 sem_wait                 ),
    SYM("sem_trywait",              sem_trywait              ),
    SYM("sem_post",                 sem_post                 ),

    /* ------------------------------------------------------------------ */
    /* POSIX — time                                                        */
    /* ------------------------------------------------------------------ */
    SYM("clock_gettime",    clock_gettime    ),
    SYM("gettimeofday",     gettimeofday     ),
    SYM("usleep",           duneos_usleep    ),
    SYM("sleep",            duneos_sleep     ),
    SYM("nanosleep",        duneos_nanosleep ),
    SYM_P("settimeofday",   duneos_settimeofday, DUNEOS_PERM_TIME),

    /* ------------------------------------------------------------------ */
    /* String & memory utilities (pure — no I/O)                          */
    /* ------------------------------------------------------------------ */
    SYM("memcpy",   memcpy   ),
    SYM("memmove",  memmove  ),
    SYM("memset",   memset   ),
    SYM("memcmp",   memcmp   ),
    SYM("strlen",   strlen   ),
    SYM("strnlen",  strnlen  ),
    SYM("strcpy",   strcpy   ),
    SYM("strncpy",  strncpy  ),
    SYM("strlcpy",  strlcpy  ),
    SYM("strcat",   strcat   ),
    SYM("strncat",  strncat  ),
    SYM("strcmp",   strcmp   ),
    SYM("strncmp",  strncmp  ),
    SYM("strchr",   strchr   ),
    SYM("strrchr",  strrchr  ),
    SYM("strstr",   strstr   ),
    SYM("strtol",   strtol   ),
    SYM("strtoul",  strtoul  ),
    SYM("atoi",     atoi     ),
    SYM("sprintf",   sprintf   ),
    SYM("snprintf",  snprintf  ),
    SYM("vsnprintf", vsnprintf ),
    SYM("vsprintf",  vsprintf  ),
    SYM("sscanf",    sscanf    ),
    SYM("strerror",  strerror  ),
    SYM("__errno",   __errno   ),

    /* ------------------------------------------------------------------ */
    /* GCC runtime — 64-bit integer arithmetic (Xtensa has no hw 64-div)  */
    /* ------------------------------------------------------------------ */
    SYM("__divdi3",  __divdi3  ),
    SYM("__moddi3",  __moddi3  ),
    SYM("__udivdi3", __udivdi3 ),
    SYM("__umoddi3", __umoddi3 ),

    /* ------------------------------------------------------------------ */
    /* System                                                              */
    /* ------------------------------------------------------------------ */
    SYM("esp_restart",           esp_restart               ),
    SYM("esp_get_free_heap_size", esp_get_free_heap_size    ),
    SYM("duneos_meminfo",        duneos_meminfo            ),

#ifdef CONFIG_DUNEOS_DRV_USB_CDC
    /* SPEC-usb-01 — native-USB download-mode entry + one-shot USB-mode switch.
     * Absent on USB-Serial-JTAG boards (esptool auto-reset already works). */
    SYM("duneos_reboot_download",   duneos_reboot_download   ),
    SYM("duneos_usb_set_boot_mode", duneos_usb_set_boot_mode ),
#endif

    /* ------------------------------------------------------------------ */
    /* DuneOS — lifecycle & IPC                                           */
    /* ------------------------------------------------------------------ */
    SYM("duneos_exit",                    duneos_exit                          ),
    SYM("duneos_run",                          duneos_supervisor_launch              ),
    SYM("duneos_supervisor_launch",            duneos_supervisor_launch              ),
    SYM("duneos_supervisor_running_count",     duneos_supervisor_running_count       ),
    SYM("duneos_supervisor_wait_for_completion", duneos_supervisor_wait_for_completion ),
    SYM("duneos_send",                         duneos_send                           ),
    SYM("duneos_recv",                         duneos_recv                           ),
    SYM("duneos_service_ready",                duneos_service_ready                  ),
    SYM("duneos_supervisor_list_slots",        duneos_supervisor_list_slots          ),
    SYM("duneos_supervisor_list_mem",          duneos_supervisor_list_mem            ),
    SYM("duneos_supervisor_chain",             duneos_supervisor_chain               ),
    SYM("duneos_vfs_list_mounts",              duneos_vfs_list_mounts                ),
    SYM("duneos_fs_info",                      duneos_fs_info                        ),
    SYM("duneos_vfs_flash_available",          duneos_vfs_flash_available            ),
    SYM("duneos_vfs_sd_available",             duneos_vfs_sd_available               ),
    SYM("duneos_supervisor_restart_by_name",   duneos_supervisor_restart_by_name     ),
    SYM("duneos_supervisor_stop_by_name",      duneos_supervisor_stop_by_name        ),
    SYM("duneos_supervisor_start_by_name",     duneos_supervisor_start_by_name       ),
    SYM("duneos_wdt_reset",                    duneos_supervisor_wdt_reset           ),
    SYM("duneos_child_spawn",                  duneos_child_spawn                    ),
    SYM("duneos_child_spawn_piped",            duneos_child_spawn_piped              ),
    SYM("duneos_child_wait",                   duneos_child_wait                     ),
    SYM("duneos_child_stop",                   duneos_child_stop                     ),

    /* ------------------------------------------------------------------ */
    /* DuneOS — loader (for shell's `run` command)                        */
    /* ------------------------------------------------------------------ */
    SYM("duneos_loader_load",         duneos_loader_load         ),
    SYM("duneos_loader_run",          duneos_loader_run          ),
    SYM("duneos_loader_run_captured", duneos_loader_run_captured ),
    SYM("duneos_loader_run_captured_streamed", duneos_loader_run_captured_streamed),
    SYM("duneos_loader_get_captured_exit_code", duneos_loader_get_captured_exit_code),
    SYM("duneos_loader_unload",       duneos_loader_unload       ),
    SYM("duneos_loader_get_manifest", duneos_loader_get_manifest ),

#ifdef CONFIG_DUNEOS_DRV_WIFI
    /* ------------------------------------------------------------------ */
    /* WiFi STA — duneos_wifi_* wrappers                                  */
    /* ------------------------------------------------------------------ */
    SYM_P("duneos_wifi_init",            duneos_wifi_init,            DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_sta_connect",     duneos_wifi_sta_connect,     DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_sta_disconnect",  duneos_wifi_sta_disconnect,  DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_scan",            duneos_wifi_scan,            DUNEOS_PERM_NET),
    SYM_P("duneos_wifi_survey",          duneos_wifi_survey,          DUNEOS_PERM_NET),
    SYM_P("duneos_netif_wait_ip",        duneos_netif_wait_ip,        DUNEOS_PERM_NET),

    /* ------------------------------------------------------------------ */
    /* BSD sockets — lwIP POSIX layer                                     */
    /* Apps reference these as "socket", "connect", etc.  The lwip_       */
    /* prefix is the real link-time name in the ESP-IDF binary.           */
    /* ------------------------------------------------------------------ */
    SYM_P("socket",       duneos_socket,   DUNEOS_PERM_NET),
    SYM_P("bind",         duneos_sock_bind,    DUNEOS_PERM_NET),
    SYM_P("listen",       duneos_sock_listen,  DUNEOS_PERM_NET),
    SYM_P("accept",       duneos_accept,   DUNEOS_PERM_NET),
    SYM_P("connect",      duneos_sock_connect, DUNEOS_PERM_NET),
    SYM_P("send",         duneos_sock_send,    DUNEOS_PERM_NET),
    SYM_P("recv",         duneos_sock_recv,    DUNEOS_PERM_NET),
    SYM_P("sendto",       duneos_sock_sendto,  DUNEOS_PERM_NET),
    SYM_P("recvfrom",     duneos_sock_recvfrom, DUNEOS_PERM_NET),
    SYM_P("setsockopt",   duneos_sock_setsockopt, DUNEOS_PERM_NET),
    SYM_P("getsockopt",   duneos_sock_getsockopt, DUNEOS_PERM_NET),
    SYM_P("shutdown",     duneos_sock_shutdown, DUNEOS_PERM_NET),
    SYM_P("getaddrinfo",  lwip_getaddrinfo, DUNEOS_PERM_NET),
    SYM_P("freeaddrinfo", lwip_freeaddrinfo, DUNEOS_PERM_NET),
    SYM_P("inet_addr",    ipaddr_addr,      DUNEOS_PERM_NET),
    SYM_P("inet_ntoa_r",  ip4addr_ntoa_r,  DUNEOS_PERM_NET),
    SYM_P("inet_ntop",    lwip_inet_ntop,  DUNEOS_PERM_NET),
    SYM_P("inet_pton",    lwip_inet_pton,  DUNEOS_PERM_NET),
#endif /* CONFIG_DUNEOS_DRV_WIFI */

    /* Net info getters — always exported (real driver when present, else an
     * -ENODEV stub above) so net tools resolve their symbols and load on any
     * board, then report the interface down instead of failing to start. */
    SYM_P("duneos_wifi_get_info",        duneos_wifi_get_info,        DUNEOS_PERM_NET),
    SYM_P("duneos_eth_get_info",         duneos_eth_get_info,         DUNEOS_PERM_NET),

    /* Sentinel */
    { NULL, NULL, 0 },
};

const duneos_symbol_t *duneos_symbol_table_get(void)
{
    return s_symbol_table;
}

