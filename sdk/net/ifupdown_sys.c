#include "duneos/ifupdown_sys.h"

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/route.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <duneos/bin_args.h>

extern void duneos_exit(int code);
extern int ioctl(int fd, unsigned long request, ...);

static int sys_read(void *ctx, const char *path, char *buf, size_t cap)
{
    (void)ctx;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;
    size_t len = 0;
    while (len + 1 < cap) {
        ssize_t n = read(fd, buf + len, cap - 1 - len);
        if (n <= 0) break;
        len += (size_t)n;
    }
    close(fd);
    return (int)len;
}

static void sys_say(void *ctx, const char *text)
{
    (void)ctx;
    write(STDERR_FILENO, text, strlen(text));
    write(STDERR_FILENO, "\r\n", 2);
}

static void sys_out(void *ctx, const char *text)
{
    (void)ctx;
    write(STDOUT_FILENO, text, strlen(text));
    write(STDOUT_FILENO, "\r\n", 2);
}

static void fill_name(struct ifreq *r, const char *name)
{
    memset(r, 0, sizeof(*r));
    strncpy(r->ifr_name, name, IF_NAMESIZE - 1);
}

static void put_addr(struct sockaddr *sa, uint32_t addr)
{
    struct sockaddr_in *in = (struct sockaddr_in *)sa;
    memset(in, 0, sizeof(*in));
    in->sin_len = sizeof(*in);
    in->sin_family = AF_INET;
    in->sin_addr.s_addr = addr;
}

static int req(void *ctx, int cmd, struct ifreq *r)
{
    ifu_sys_t *s = ctx;
    return ioctl(s->sock, cmd, r) == 0 ? 0 : -errno;
}

static int op_exists(void *ctx, const char *name)
{
    (void)ctx;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return 0;
    int found = 0;
    for (const struct ifaddrs *i = list; i && !found; i = i->ifa_next) found = strcmp(i->ifa_name, name) == 0;
    freeifaddrs(list);
    return found;
}

static int op_set_flags(void *ctx, const char *name, bool up)
{
    struct ifreq r;
    fill_name(&r, name);
    r.ifr_flags = up ? IFF_UP : 0;
    return req(ctx, SIOCSIFFLAGS, &r);
}

static int op_set_addr(void *ctx, const char *name, uint32_t addr)
{
    struct ifreq r;
    fill_name(&r, name);
    put_addr(&r.ifr_addr, addr);
    return req(ctx, SIOCSIFADDR, &r);
}

static int op_set_netmask(void *ctx, const char *name, uint32_t mask)
{
    struct ifreq r;
    fill_name(&r, name);
    put_addr(&r.ifr_netmask, mask);
    return req(ctx, SIOCSIFNETMASK, &r);
}

static int op_set_method(void *ctx, const char *name, int method)
{
    struct ifreq r;
    fill_name(&r, name);
    r.ifr_ifru.ifru_ivalue = method;
    return req(ctx, DUNEOS_SIOCSIFMETHOD, &r);
}

static int op_method_dhcp(void *ctx, const char *name)
{
    return op_set_method(ctx, name, DUNEOS_IF_METHOD_DHCP);
}

static int op_method_static(void *ctx, const char *name)
{
    return op_set_method(ctx, name, DUNEOS_IF_METHOD_STATIC);
}

static int op_set_metric(void *ctx, const char *name, uint32_t metric)
{
    struct ifreq r;
    fill_name(&r, name);
    r.ifr_metric = (int)metric;
    return req(ctx, SIOCSIFMETRIC, &r);
}

static int op_add_gateway(void *ctx, const char *name, uint32_t gw)
{
    ifu_sys_t *s = ctx;
    struct rtentry rt;
    char dev[IF_NAMESIZE];
    memset(&rt, 0, sizeof(rt));
    strncpy(dev, name, sizeof(dev) - 1);
    dev[sizeof(dev) - 1] = '\0';
    put_addr(&rt.rt_dst, 0);
    put_addr(&rt.rt_genmask, 0);
    put_addr(&rt.rt_gateway, gw);
    rt.rt_flags = DUNEOS_RTF_UP | DUNEOS_RTF_GATEWAY;
    rt.rt_dev = dev;
    return ioctl(s->sock, SIOCADDRT, &rt) == 0 ? 0 : -errno;
}

static int op_dhcp_stop(void *ctx, const char *name)
{
    struct ifreq r;
    fill_name(&r, name);
    return req(ctx, DUNEOS_SIOCSDHCPSTOP, &r);
}

static int op_state_read(void *ctx, char *buf, size_t cap)
{
    return sys_read(ctx, IFU_STATE_PATH, buf, cap);
}

static int op_state_write(void *ctx, const char *buf, size_t len)
{
    (void)ctx;
    mkdir("/run/network", 0755);
    int fd = open(IFU_STATE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -errno;
    ssize_t w = len > 0 ? write(fd, buf, len) : 0;
    int err = errno;
    close(fd);
    return w == (ssize_t)len ? 0 : -err;
}

int ifu_sys_open(ifu_sys_t *sys, const char *prog, ifu_io_t *io, ifu_ops_t *ops)
{
    sys->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sys->sock < 0) return -errno;
    *io = (ifu_io_t){ .ctx = sys, .read = sys_read, .say = sys_say, .prog = prog };
    *ops = (ifu_ops_t){
        .ctx = sys,
        .exists = op_exists,
        .set_flags = op_set_flags,
        .set_addr = op_set_addr,
        .set_netmask = op_set_netmask,
        .set_method_dhcp = op_method_dhcp,
        .set_method_static = op_method_static,
        .set_metric = op_set_metric,
        .add_gateway = op_add_gateway,
        .dhcp_stop = op_dhcp_stop,
        .state_read = op_state_read,
        .state_write = op_state_write,
        .say = sys_say,
        .out = sys_out,
    };
    return 0;
}

void ifu_sys_close(ifu_sys_t *sys)
{
    if (sys->sock >= 0) close(sys->sock);
    sys->sock = -1;
}

#define MAIN_MAX_ARGS 16

void ifu_sys_main(const char *prog, bool down)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAIN_MAX_ARGS];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, MAIN_MAX_ARGS);

    char rpath[128];
    for (int i = 1; i + 1 < argc; i++) {
        size_t l = strlen(argv[i]);
        if (argv[i][0] != '-' || l < 2 || argv[i][l - 1] != 'i') continue;
        if (strlen(argv[i + 1]) + strlen(cwd ? cwd : "") + 2 > sizeof(rpath)) {
            duneos_bin_err(prog, "file name too long");
            duneos_exit(1);
        }
        duneos_bin_resolve(argv[i + 1], cwd ? cwd : "", rpath, sizeof(rpath));
        argv[i + 1] = rpath;
        break;
    }

    ifu_sys_t sys;
    ifu_io_t io;
    ifu_ops_t ops;
    if (ifu_sys_open(&sys, prog, &io, &ops) != 0) {
        duneos_bin_err(prog, "cannot open a control socket");
        duneos_exit(1);
    }
    int rc = ifu_cli(down, argc, argv, &io, &ops);
    ifu_sys_close(&sys);
    if (rc != 0) duneos_exit(rc);
}
