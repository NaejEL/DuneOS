/*
 * An Ethernet-only build links (NET-CORE-02a): the network layer (netdev, its ioctl face, the
 * call-time permission, the socket bridge), eth_netif.c and drv_eth.c are compiled with
 * CONFIG_DUNEOS_DRV_ETH and without CONFIG_DUNEOS_DRV_WIFI, over the simulated lwIP and a fake
 * Ethernet HAL. Nothing of drv_wifi.c, wifi_netif.c or wifi_ap_netif.c is in the link, so a
 * reference from the network layer to the WiFi side is an undefined symbol here. socket_abi_freeze.c
 * is not part of it: it is static assertions against the real lwIP headers, and builds on the target.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <sys/socket.h>

#include "lwip/api.h"
#include "lwip/dns.h"
#include "lwip/lwip_sim.h"
#include "lwip/priv/sockets_priv.h"
#include "duneos/abi.h"
#include "duneos/driver_init.h"
#include "duneos/lwip_window.h"
#include "duneos/net_stack.h"
#include "duneos/net.h"
#include "duneos/netdev.h"
#include "duneos/supervisor.h"
#include "duneos/vfs_posix.h"
#include "duneos/vfs_socket.h"
#include "eth_netif.h"
#include "hal_eth_fake.h"
#include "tassert.h"

#ifdef CONFIG_DUNEOS_DRV_WIFI
#error "this suite is the build without WiFi"
#endif

static duneos_vfs_t g_v;

duneos_vfs_t *duneos_vfs_get(void)
{
    return &g_v;
}

/* ---- the supervisor, as far as the network layer reaches it ----------------------------------- */

bool duneos_supervisor_signal_point(void) { return false; }
void duneos_supervisor_io_enter(void) {}
void duneos_supervisor_io_leave(void) {}
bool duneos_supervisor_stop_pending(void) { return false; }
bool duneos_supervisor_stop_overdue(void) { return false; }

err_t dns_gethostbyname_addrtype(const char *n, ip_addr_t *a, dns_found_callback f, void *arg,
                                 u8_t t)
{
    (void)n; (void)a; (void)f; (void)arg; (void)t;
    return ERR_VAL;
}

#include <stdlib.h>
#include "lwip/memp.h"

void *memp_malloc(memp_t type)
{
    (void)type;
    return calloc(1, NETDB_ELEM_SIZE);
}

void memp_free(memp_t type, void *mem)
{
    (void)type;
    free(mem);
}

char *ipaddr_ntoa_r(const ip_addr_t *a, char *buf, int len)
{
    return ip4addr_ntoa_r(ip_2_ip4(a), buf, len);
}

bool duneos_supervisor_check_app_writable_ptr(const void *p, size_t len)
{
    (void)len;
    return p != NULL;
}

bool duneos_supervisor_check_user_ptr(const void *p, size_t len)
{
    return duneos_supervisor_check_app_writable_ptr(p, len);
}

int duneos_supervisor_current_owner(uint32_t *perms, const char **name)
{
    *perms = ~0u;
    *name  = "test";
    return 0;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

/* ---- the driver registry and the device node --------------------------------------------------- */

static duneos_driver_init_fn s_drv_init;
static int                   s_dev_registered;

void _duneos_driver_record(int prio, duneos_driver_init_fn fn, const char *name)
{
    (void)prio; (void)name;
    s_drv_init = fn;
}

int duneos_dev_register(const void *drv)
{
    (void)drv;
    s_dev_registered++;
    return 0;
}

/* ---- the lwIP socket layer: only what a socket() reaches answers ------------------------------- */

#define SOCKET_OFFSET 56

int lwip_socket(int domain, int type, int protocol)
{
    (void)domain; (void)type; (void)protocol;
    return SOCKET_OFFSET;
}

struct lwip_sock *lwip_socket_dbg_get_socket(int fd)
{
    (void)fd;
    return NULL;
}

int lwip_close(int h) { (void)h; return 0; }

void duneos_window_new(struct netconn *conn)  { (void)conn; }
void duneos_window_data(struct netconn *conn) { (void)conn; }

#define UNUSED_FAIL(...) do { errno = ENOSYS; return -1; } while (0)

int lwip_accept(int h, struct sockaddr *a, socklen_t *l) { (void)h; (void)a; (void)l; UNUSED_FAIL(); }
int lwip_connect(int h, const struct sockaddr *n, socklen_t l) { (void)h; (void)n; (void)l; UNUSED_FAIL(); }
int lwip_bind(int h, const struct sockaddr *n, socklen_t l) { (void)h; (void)n; (void)l; UNUSED_FAIL(); }
int lwip_listen(int h, int b) { (void)h; (void)b; UNUSED_FAIL(); }
ssize_t lwip_send(int h, const void *d, size_t n, int f) { (void)h; (void)d; (void)n; (void)f; UNUSED_FAIL(); }
ssize_t lwip_recv(int h, void *m, size_t n, int f) { (void)h; (void)m; (void)n; (void)f; UNUSED_FAIL(); }
ssize_t lwip_sendto(int h, const void *d, size_t n, int f, const struct sockaddr *t, socklen_t tl)
{ (void)h; (void)d; (void)n; (void)f; (void)t; (void)tl; UNUSED_FAIL(); }
ssize_t lwip_recvfrom(int h, void *m, size_t n, int f, struct sockaddr *fr, socklen_t *fl)
{ (void)h; (void)m; (void)n; (void)f; (void)fr; (void)fl; UNUSED_FAIL(); }
ssize_t lwip_sendmsg(int h, const struct msghdr *m, int f) { (void)h; (void)m; (void)f; UNUSED_FAIL(); }
ssize_t lwip_recvmsg(int h, struct msghdr *m, int f) { (void)h; (void)m; (void)f; UNUSED_FAIL(); }
int lwip_getsockname(int h, struct sockaddr *a, socklen_t *l) { (void)h; (void)a; (void)l; UNUSED_FAIL(); }
int lwip_getpeername(int h, struct sockaddr *a, socklen_t *l) { (void)h; (void)a; (void)l; UNUSED_FAIL(); }
int lwip_getaddrinfo(const char *n, const char *sv, const struct addrinfo *hi, struct addrinfo **res)
{ (void)n; (void)sv; (void)hi; (void)res; UNUSED_FAIL(); }
void lwip_freeaddrinfo(struct addrinfo *ai) { (void)ai; }
int lwip_setsockopt(int h, int l, int o, const void *v, socklen_t n) { (void)h; (void)l; (void)o; (void)v; (void)n; UNUSED_FAIL(); }
int lwip_getsockopt(int h, int l, int o, void *v, socklen_t *n) { (void)h; (void)l; (void)o; (void)v; (void)n; UNUSED_FAIL(); }
int lwip_shutdown(int h, int how) { (void)h; (void)how; UNUSED_FAIL(); }
ssize_t lwip_read(int h, void *m, size_t n) { (void)h; (void)m; (void)n; UNUSED_FAIL(); }
ssize_t lwip_write(int h, const void *d, size_t n) { (void)h; (void)d; (void)n; UNUSED_FAIL(); }
int lwip_fcntl(int h, int cmd, int val) { (void)h; (void)cmd; (void)val; UNUSED_FAIL(); }
int lwip_ioctl(int h, long cmd, void *arg) { (void)h; (void)cmd; (void)arg; UNUSED_FAIL(); }
int lwip_poll(struct pollfd *p, nfds_t n, int timeout) { (void)p; (void)n; (void)timeout; UNUSED_FAIL(); }

/* ---- the suite ------------------------------------------------------------------------------ */

static void test_sockets_work_on_an_ethernet_only_board(void)
{
    hal_eth_fake_reset();
    duneos_vfs_core_init(&g_v);
    CHECK_INT(duneos_vfs_waits_init(&g_v), 0);

    /* Before any link: the socket layer refuses. */
    CHECK(!duneos_net_stack_up());
    errno = 0;
    CHECK_INT(duneos_sock_socket(AF_INET, SOCK_STREAM, 0), -1);
    CHECK_INT(errno, ENETDOWN);

    CHECK(s_drv_init != NULL);
    s_drv_init();
    CHECK_INT(hal_eth_fake.init_calls, 1);
    CHECK_INT(s_dev_registered, 1);
    CHECK(duneos_net_stack_up());

    CHECK_INT(eth_netif_attach(), -EEXIST);
    CHECK(netdev_find("eth0") >= 0);

    int fd = duneos_sock_socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

/* NET-CORE-02a AC7, through the socket fd: the ioctl sequence `ifup` issues is applied once, before
 * the first carrier, and holds across link cycles. */
static int fd_ioctl(int fd, int cmd, void *arg)
{
    return duneos_vfs_ioctl(&g_v, fd, cmd, arg);
}

static struct duneos_ifreq eth_req(void)
{
    struct duneos_ifreq r;
    memset(&r, 0, sizeof(r));
    strcpy(r.ifr_name, "eth0");
    return r;
}

static void test_a_stanza_through_a_socket_fd_applies_once_and_holds(void)
{
    const uint32_t ip = 192u | 168u << 8 | 7u << 16 | 2u << 24;
    const uint32_t mask = 255u | 255u << 8 | 255u << 16;
    int fd = duneos_sock_socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0);

    hal_eth_fake_link(false, 0, false);
    struct duneos_ifreq r = eth_req();
    r.u.in.sin_family = 2;
    r.u.in.sin_addr = ip;
    CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCSIFADDR, &r), 0);
    r = eth_req();
    r.u.in.sin_family = 2;
    r.u.in.sin_addr = mask;
    CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCSIFNETMASK, &r), 0);
    r = eth_req();
    r.u.ivalue = 50;
    CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCSIFMETRIC, &r), 0);

    for (int cycle = 0; cycle < 3; cycle++) {
        hal_eth_fake_link(true, 100, true);
        r = eth_req();
        CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCGIFADDR, &r), 0);
        CHECK_INT(r.u.in.sin_addr, ip);
        r = eth_req();
        CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCGIFMETRIC, &r), 0);
        CHECK_INT(r.u.ivalue, 50);
        r = eth_req();
        CHECK_INT(fd_ioctl(fd, DUNEOS_SIOCGIFMETHOD, &r), 0);
        CHECK_INT(r.u.ivalue, DUNEOS_IF_METHOD_STATIC);
        hal_eth_fake_link(false, 0, false);
    }
    CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
}

int main(void)
{
    test_sockets_work_on_an_ethernet_only_board();
    test_a_stanza_through_a_socket_fd_applies_once_and_holds();
    return t_report("test_net_ethonly");
}
