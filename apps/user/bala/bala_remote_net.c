#include "bala_remote_net.h"

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "duneos/ambient.h"
#include "duneos/battery_ioctl.h"
#include "duneos/httpd.h"
#include "duneos/libdune.h"
#include "duneos/socket.h"

#define PAGE_FILE "drive_remote.html"

extern int getentropy(void *buf, size_t len);

static httpd_t   *s_srv;
static bala_remote_t *s_rem;
static bool      s_listening;
static bala_run_t *s_run;

static uint32_t op_now_ms(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec * 1000u + (uint32_t)ts.tv_nsec / 1000000u;
}

static void release_srv(void)
{
    if (!s_srv) return;
    httpd_close(s_srv);
    free(s_srv);
    s_srv = NULL;
    s_listening = false;
}

static int op_listen(void *ctx, uint16_t port)
{
    (void)ctx;
    if (!s_srv) {
        s_srv = malloc(sizeof(*s_srv));
        if (!s_srv) return -ENOMEM;
        httpd_init(s_srv);
        httpd_route(s_srv, "/", bala_remote_h_page, s_rem);
        httpd_route(s_srv, "/c", bala_remote_h_cmd, s_rem);
        httpd_route(s_srv, "/s", bala_remote_h_status, s_rem);
        httpd_route(s_srv, "/a", bala_remote_h_actions, s_rem);
    }
    int rc = httpd_listen(s_srv, port);
    s_listening = rc == 0;
    if (rc != 0) release_srv();
    return rc;
}

static void op_unlisten(void *ctx)
{
    (void)ctx;
    release_srv();
}

static int op_addrs(void *ctx, bala_net_addr_t *out, int max)
{
    (void)ctx;
    struct ifaddrs *list = NULL;
    if (getifaddrs(&list) != 0) return -1;
    int n = 0;
    for (const struct ifaddrs *ifa = list; ifa && n < max; ifa = ifa->ifa_next) {
        if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
        uint32_t be = ((const struct sockaddr_in *)ifa->ifa_addr)->sin_addr.s_addr;
        out[n].addr = ntohl(be);
        n++;
    }
    freeifaddrs(list);
    return n;
}

static int op_entropy(void *ctx, uint8_t *buf, size_t n)
{
    (void)ctx;
    return getentropy(buf, n);
}

static void op_post(void *ctx, float speed, float turn)
{
    (void)ctx;
    bala_run_post(s_run, BALA_SRC_REMOTE, speed, turn);
}

static void op_trick(void *ctx, bala_trick_id_t id)
{
    (void)ctx;
    bala_run_trick_src(s_run, BALA_SRC_REMOTE, id);
}

static const bala_remote_ops_t s_ops = {
    .ctx = NULL,
    .now_ms = op_now_ms,
    .listen = op_listen,
    .unlisten = op_unlisten,
    .addrs = op_addrs,
    .entropy = op_entropy,
    .post = op_post,
    .trick = op_trick,
    .log = bala_klog_line,
    .out = bala_out_line,
};

bala_remote_t *bala_remote_net_init(bala_run_t *run, uint16_t port)
{
    bala_remote_t *r = malloc(sizeof(*r));
    if (!r) return NULL;
    s_run = run;
    bala_remote_init(r, &s_ops, port);

    char path[BALA_REMOTE_PATH_MAX];
    if (DUNEOS_SHARE_PATH(PAGE_FILE, path, sizeof(path)) == 0) bala_remote_set_page(r, path);
    s_rem = r;
    return r;
}

void bala_remote_net_fds(fd_set *rd, fd_set *wr, int *maxfd)
{
    if (s_listening) httpd_fd_set(s_srv, rd, wr, maxfd);
}

bool bala_remote_net_busy(void)
{
    return s_listening && httpd_busy(s_srv);
}

int bala_remote_net_service(fd_set *rd, fd_set *wr)
{
    if (!s_listening) return 0;
    int n = httpd_service(s_srv, rd, wr);
    return n < 0 ? 0 : n;
}

int bala_remote_net_battery(void)
{
    battery_info_t b;
    int fd = open(AMBIENT_BATTERY_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, &b, sizeof(b));
    close(fd);
    return n == (int)sizeof(b) && b.percent <= 100 ? (int)b.percent : -1;
}

void bala_remote_net_close(void)
{
    release_srv();
}
