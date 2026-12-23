/*
 * test_gpio_v2.c — the GPIO v2 line-request engine (drivers/gpio/gpio_v2.c) over
 * a fake chip, through the SHIPPED devfs (vfs_dev.c is #included) and the native
 * dispatch: a request returns an fd of the global table, values and edge events
 * go through it, closing it releases the lines, and the pre-v2 ioctl numbers
 * are gone.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>

#include "../../kernel/duneos_kernel/src/vfs_dev.c"
#include "../../kernel/duneos_kernel/src/drivers/gpio/gpio_v2.h"
#include "duneos/gpio_ioctl.h"
#include "tassert.h"

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag; (void)fmt;
}

bool duneos_supervisor_stop_pending(void) { return false; }

/* The slot's fd_mask: what the supervisor closes when the app dies. */
static uint64_t g_tracked;

void duneos_supervisor_track_fd(int fd)
{
    if (fd >= 3 && fd < 64) g_tracked |= 1ULL << fd;
}

void duneos_supervisor_untrack_fd(int fd)
{
    if (fd >= 3 && fd < 64) g_tracked &= ~(1ULL << fd);
}

static duneos_vfs_t g_v;

duneos_vfs_t *duneos_vfs_get(void) { return &g_v; }

int duneos_vfs_mount_native(const char *path, const duneos_vfs_backend_t *be, void *ctx)
{
    return duneos_vfs_mount(&g_v.mounts, path, be, ctx);
}

int duneos_vfs_mount_pseudofs(void) { return 0; }

static uint64_t g_now_us = 5000000;

uint64_t duneos_hal_monotonic_us(void) { return g_now_us += 10; }

/* The app side: libc's ioctl() semantics over the native dispatch. */
int ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    int rc = duneos_vfs_ioctl(&g_v, fd, (int)(unsigned)req, arg);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return rc;
}

/* ---- the fake chip ---------------------------------------------------------- */

#define CHIP_LINES 40

static int      g_level[CHIP_LINES];
static int      g_output[CHIP_LINES];
static int      g_bias[CHIP_LINES];
static unsigned g_edges[CHIP_LINES];
static void   (*g_isr[CHIP_LINES])(void *);
static void    *g_isr_arg[CHIP_LINES];

static int fake_set_dir(void *ctx, unsigned line, bool output)
{
    (void)ctx;
    g_output[line] = output;
    return 0;
}

static int fake_set_bias(void *ctx, unsigned line, int bias)
{
    (void)ctx;
    g_bias[line] = bias;
    return 0;
}

static int fake_get(void *ctx, unsigned line)
{
    (void)ctx;
    return g_level[line];
}

static int fake_set(void *ctx, unsigned line, int value)
{
    (void)ctx;
    g_level[line] = value;
    return 0;
}

static int fake_set_edge(void *ctx, unsigned line, unsigned edges, void (*isr)(void *), void *arg)
{
    (void)ctx;
    g_edges[line]   = edges;
    g_isr[line]     = isr;
    g_isr_arg[line] = arg;
    return 0;
}

static const gpio_v2_chip_ops_t g_ops = {
    .set_dir = fake_set_dir, .set_bias = fake_set_bias, .get = fake_get,
    .set = fake_set, .set_edge = fake_set_edge,
};

static int chip_ioctl(duneos_devfd_t *fd, int cmd, void *arg)
{
    (void)fd;
    gpio_v2_chip_t chip = { .ops = &g_ops, .ctx = NULL, .name = "gpiochip0", .lines = CHIP_LINES };
    int rc = gpio_v2_chip_ioctl(&chip, (unsigned)cmd, arg);
    if (rc < 0) {
        errno = -rc;
        return -1;
    }
    return rc;
}

static const duneos_dev_driver_t g_chip_drv = { .name = "gpiochip0", .ioctl = chip_ioctl };

static void fire(unsigned line, int level)
{
    g_level[line] = level;
    CHECK(g_isr[line] != NULL);
    if (g_isr[line]) g_isr[line](g_isr_arg[line]);
}

static int chip_fd(void)
{
    int fd = duneos_vfs_open(&g_v, "/dev/gpiochip0", O_RDWR, 0);
    CHECK(fd >= 0);
    return fd;
}

/* ---- tests ------------------------------------------------------------------ */

static void test_two_output_lines_give_a_line_fd_and_drive_by_mask(void)
{
    int chip = chip_fd();
    uint32_t off[2]   = { 21, 22 };
    uint64_t flags[2] = { GPIO_V2_LINE_FLAG_OUTPUT, GPIO_V2_LINE_FLAG_OUTPUT };
    int req = gpio_v2_request(chip, off, 2, flags, 0, "test");
    CHECK(req >= 0);
    CHECK(req != chip);
    CHECK_INT(g_output[21], 1);
    CHECK_INT(g_output[22], 1);

    CHECK_INT(gpio_v2_set(req, 0x3, 0x1), 0);
    CHECK_INT(g_level[21], 1);
    CHECK_INT(g_level[22], 0);

    CHECK_INT(gpio_v2_set(req, 0x2, 0x2), 0);   /* only line 1 */
    CHECK_INT(g_level[21], 1);
    CHECK_INT(g_level[22], 1);

    uint64_t bits = 0;
    CHECK_INT(gpio_v2_get(req, 0, &bits), 0);
    CHECK_INT(bits, 0x3);

    CHECK_INT(duneos_vfs_close(&g_v, req), 0);
    CHECK_INT(duneos_vfs_close(&g_v, chip), 0);
}

static void test_initial_output_values_and_per_line_flags(void)
{
    int chip = chip_fd();
    uint32_t off[3]   = { 1, 2, 3 };
    uint64_t flags[3] = { GPIO_V2_LINE_FLAG_OUTPUT,
                          GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_BIAS_PULL_UP,
                          GPIO_V2_LINE_FLAG_OUTPUT | GPIO_V2_LINE_FLAG_ACTIVE_LOW };
    int req = gpio_v2_request(chip, off, 3, flags, 0x1, "test");   /* line 1 high */
    CHECK(req >= 0);
    CHECK_INT(g_output[1], 1);
    CHECK_INT(g_level[1], 1);
    CHECK_INT(g_output[2], 0);
    CHECK_INT(g_bias[2], GPIO_V2_BIAS_UP);
    CHECK_INT(g_level[3], 1);   /* logical 0 on an active-low line is the physical high */

    CHECK_INT(gpio_v2_set(req, 0x4, 0x4), 0);
    CHECK_INT(g_level[3], 0);
    uint64_t bits = 0;
    CHECK_INT(gpio_v2_get(req, 0x4, &bits), 0);
    CHECK_INT(bits, 0x4);

    CHECK_INT(gpio_v2_set(req, 0x2, 0x2), -1);   /* line 2 is an input */
    CHECK_INT(errno, EPERM);
    CHECK_INT(gpio_v2_set(req, 0, 0), -1);
    CHECK_INT(errno, EINVAL);

    duneos_vfs_close(&g_v, req);
    duneos_vfs_close(&g_v, chip);
}

static void test_a_falling_edge_is_read_from_the_line_fd(void)
{
    int chip = chip_fd();
    uint32_t off[2]   = { 7, 8 };
    uint64_t flags[2] = { GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_FALLING,
                          GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_RISING };
    int req = gpio_v2_request(chip, off, 2, flags, 0, "test");
    CHECK(req >= 0);
    CHECK_INT(duneos_vfs_fcntl(&g_v, req, F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(g_edges[7], GPIO_V2_EDGE_FALLING);
    CHECK_INT(g_edges[8], GPIO_V2_EDGE_RISING);

    struct gpio_v2_line_event ev[4];
    CHECK_INT(duneos_vfs_read(&g_v, req, ev, sizeof ev), -EAGAIN);   /* nothing yet, no wait */

    fire(7, 0);
    CHECK_INT(duneos_vfs_read(&g_v, req, ev, sizeof ev), sizeof(ev[0]));
    CHECK_INT(ev[0].id, GPIO_V2_LINE_EVENT_FALLING_EDGE);
    CHECK_INT(ev[0].offset, 7);
    CHECK_INT(ev[0].seqno, 1);
    CHECK(ev[0].timestamp_ns > 5000000ULL * 1000);

    fire(8, 1);
    fire(7, 0);
    CHECK_INT(duneos_vfs_read(&g_v, req, ev, sizeof ev), 2 * sizeof(ev[0]));
    CHECK_INT(ev[0].id, GPIO_V2_LINE_EVENT_RISING_EDGE);
    CHECK_INT(ev[0].offset, 8);
    CHECK_INT(ev[1].id, GPIO_V2_LINE_EVENT_FALLING_EDGE);
    CHECK_INT(ev[1].seqno, 3);

    char small[8];
    fire(7, 0);
    CHECK_INT(duneos_vfs_read(&g_v, req, small, sizeof small), -EINVAL);

    duneos_vfs_close(&g_v, req);
    CHECK_INT(g_edges[7], 0);
    CHECK_INT(g_edges[8], 0);
    duneos_vfs_close(&g_v, chip);
}

static void test_events_stay_with_their_own_request(void)
{
    int chip = chip_fd();
    uint32_t a_off[1] = { 10 }, b_off[1] = { 11 };
    uint64_t f[1]     = { GPIO_V2_LINE_FLAG_EDGE_FALLING };
    int a = gpio_v2_request(chip, a_off, 1, f, 0, "a");
    int b = gpio_v2_request(chip, b_off, 1, f, 0, "b");
    CHECK(a >= 0 && b >= 0);
    CHECK_INT(duneos_vfs_fcntl(&g_v, a, F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(duneos_vfs_fcntl(&g_v, b, F_SETFL, O_NONBLOCK), 0);

    fire(11, 0);
    fire(10, 0);
    struct gpio_v2_line_event ev;
    CHECK_INT(duneos_vfs_read(&g_v, a, &ev, sizeof ev), sizeof ev);
    CHECK_INT(ev.offset, 10);
    CHECK_INT(duneos_vfs_read(&g_v, a, &ev, sizeof ev), -EAGAIN);
    CHECK_INT(duneos_vfs_read(&g_v, b, &ev, sizeof ev), sizeof ev);
    CHECK_INT(ev.offset, 11);

    duneos_vfs_close(&g_v, a);
    duneos_vfs_close(&g_v, b);
    duneos_vfs_close(&g_v, chip);
}

static void test_closing_the_line_fd_releases_the_lines(void)
{
    int chip = chip_fd();
    uint32_t off[2]   = { 30, 31 };
    uint64_t flags[2] = { GPIO_V2_LINE_FLAG_OUTPUT, GPIO_V2_LINE_FLAG_OUTPUT };
    int first = gpio_v2_request(chip, off, 2, flags, 0, "first");
    CHECK(first >= 0);

    CHECK_INT(gpio_v2_request(chip, off, 1, flags, 0, "second"), -1);
    CHECK_INT(errno, EBUSY);

    struct gpio_v2_line_info li = { .offset = 30 };
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &li), 0);
    CHECK(li.flags & GPIO_V2_LINE_FLAG_USED);
    CHECK(li.flags & GPIO_V2_LINE_FLAG_OUTPUT);

    CHECK_INT(duneos_vfs_close(&g_v, first), 0);
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &li), 0);
    CHECK(!(li.flags & GPIO_V2_LINE_FLAG_USED));

    int again = gpio_v2_request(chip, off, 2, flags, 0, "again");
    CHECK(again >= 0);
    duneos_vfs_close(&g_v, again);
    duneos_vfs_close(&g_v, chip);
}

static void test_the_pre_v2_ioctls_are_gone(void)
{
    int chip = chip_fd();
    unsigned char old_req[4] = { 21, 1, 1, 0 };
    for (int cmd = 1; cmd <= 6; cmd++)
        CHECK_INT(duneos_vfs_ioctl(&g_v, chip, cmd, old_req), -ENOTTY);
    duneos_vfs_close(&g_v, chip);
}

static void test_chip_info_and_request_validation(void)
{
    int chip = chip_fd();
    struct gpiochip_info info;
    CHECK_INT(ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info), 0);
    CHECK_STR(info.name, "gpiochip0");
    CHECK_INT(info.lines, CHIP_LINES);

    struct gpio_v2_line_request *rq = calloc(1, sizeof(*rq));
    rq->num_lines  = 1;
    rq->offsets[0] = CHIP_LINES;                       /* off the end */
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINE_IOCTL, rq), -1);
    CHECK_INT(errno, EINVAL);

    rq->offsets[0]    = 5;
    rq->config.flags  = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_OUTPUT;
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINE_IOCTL, rq), -1);
    CHECK_INT(errno, EINVAL);

    rq->config.flags  = GPIO_V2_LINE_FLAG_OUTPUT | GPIO_V2_LINE_FLAG_EDGE_RISING;
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINE_IOCTL, rq), -1);
    CHECK_INT(errno, EINVAL);

    rq->config.flags  = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_OPEN_DRAIN;
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINE_IOCTL, rq), -1);
    CHECK_INT(errno, ENOTSUP);

    rq->num_lines = 17;
    rq->config.flags = GPIO_V2_LINE_FLAG_INPUT;
    CHECK_INT(ioctl(chip, GPIO_V2_GET_LINE_IOCTL, rq), -1);
    CHECK_INT(errno, ENOTSUP);

    free(rq);
    duneos_vfs_close(&g_v, chip);
}

static void test_set_config_changes_the_direction(void)
{
    int chip = chip_fd();
    uint32_t off[1]   = { 12 };
    uint64_t flags[1] = { GPIO_V2_LINE_FLAG_INPUT };
    int req = gpio_v2_request(chip, off, 1, flags, 0, "cfg");
    CHECK(req >= 0);
    CHECK_INT(g_output[12], 0);

    struct gpio_v2_line_config cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.flags = GPIO_V2_LINE_FLAG_OUTPUT;
    CHECK_INT(ioctl(req, GPIO_V2_LINE_SET_CONFIG_IOCTL, &cfg), 0);
    CHECK_INT(g_output[12], 1);
    CHECK_INT(gpio_v2_set(req, 1, 1), 0);
    CHECK_INT(g_level[12], 1);

    duneos_vfs_close(&g_v, req);
    duneos_vfs_close(&g_v, chip);
}

static void test_an_app_killed_with_a_request_open_gives_its_lines_back(void)
{
    int chip = chip_fd();
    uint32_t off[1]   = { 33 };
    uint64_t flags[1] = { GPIO_V2_LINE_FLAG_OUTPUT };
    g_tracked = 0;

    int reqs[GPIO_V2_REQ_MAX];
    for (int i = 0; i < GPIO_V2_REQ_MAX; i++) {
        uint32_t o[1] = { (uint32_t)(34 + i % 4) };
        if (i >= 4) o[0] = (uint32_t)(20 + i);
        reqs[i] = gpio_v2_request(chip, o, 1, flags, 0, "dead");
        CHECK(reqs[i] >= 0);
        CHECK(g_tracked & (1ULL << reqs[i]));
    }
    CHECK_INT(gpio_v2_request(chip, off, 1, flags, 0, "late"), -1);
    CHECK_INT(errno, ENOMEM);

    /* the supervisor closes every fd of the dead slot's mask */
    for (int fd = 3; fd < 64; fd++)
        if (g_tracked & (1ULL << fd)) CHECK_INT(duneos_vfs_close(&g_v, fd), 0);
    g_tracked = 0;

    int again = gpio_v2_request(chip, off, 1, flags, 0, "next");
    CHECK(again >= 0);
    duneos_vfs_close(&g_v, again);
    duneos_vfs_close(&g_v, chip);
}

static void test_a_request_nobody_reads_cannot_fill_the_shared_ring(void)
{
    int chip = chip_fd();
    uint32_t a_off[1] = { 13 }, b_off[1] = { 14 };
    uint64_t f[1]     = { GPIO_V2_LINE_FLAG_EDGE_FALLING };
    int a = gpio_v2_request(chip, a_off, 1, f, 0, "idle");
    int b = gpio_v2_request(chip, b_off, 1, f, 0, "busy");
    CHECK(a >= 0 && b >= 0);
    CHECK_INT(duneos_vfs_fcntl(&g_v, b, F_SETFL, O_NONBLOCK), 0);

    for (int i = 0; i < GPIO_V2_EV_RING * 2; i++) fire(13, 0);
    fire(14, 0);
    struct gpio_v2_line_event ev;
    CHECK_INT(duneos_vfs_read(&g_v, b, &ev, sizeof ev), sizeof ev);
    CHECK_INT(ev.offset, 14);

    struct gpio_v2_line_event many[GPIO_V2_EV_PER_REQ + 8];
    CHECK_INT(duneos_vfs_fcntl(&g_v, a, F_SETFL, O_NONBLOCK), 0);
    CHECK_INT(duneos_vfs_read(&g_v, a, many, sizeof many), GPIO_V2_EV_PER_REQ * sizeof(many[0]));

    duneos_vfs_close(&g_v, a);
    duneos_vfs_close(&g_v, b);
    duneos_vfs_close(&g_v, chip);
}

static void test_the_request_helper_refuses_when_the_output_values_do_not_fit(void)
{
    uint32_t off[GPIO_V2_LINE_NUM_ATTRS_MAX + 1];
    uint64_t flags[GPIO_V2_LINE_NUM_ATTRS_MAX + 1];
    for (unsigned i = 0; i < GPIO_V2_LINE_NUM_ATTRS_MAX + 1; i++) {
        off[i]   = i;
        flags[i] = GPIO_V2_LINE_FLAG_OUTPUT | ((uint64_t)i << 20);
    }
    CHECK_INT(gpio_v2_request(-1, off, GPIO_V2_LINE_NUM_ATTRS_MAX + 1, flags, 1, "x"), -1);
    CHECK_INT(errno, E2BIG);
}

int main(void)
{
    duneos_vfs_core_init(&g_v);
    CHECK_INT(duneos_vfs_mount_dev(), 0);
    CHECK_INT(duneos_dev_register(&g_chip_drv), 0);

    /* fds 0-2 are the console's on a board, and the supervisor tracks none of them */
    for (int fd = 0; fd < 3; fd++) CHECK_INT(chip_fd(), fd);

    test_two_output_lines_give_a_line_fd_and_drive_by_mask();
    test_initial_output_values_and_per_line_flags();
    test_a_falling_edge_is_read_from_the_line_fd();
    test_events_stay_with_their_own_request();
    test_closing_the_line_fd_releases_the_lines();
    test_the_pre_v2_ioctls_are_gone();
    test_chip_info_and_request_validation();
    test_set_config_changes_the_direction();
    test_an_app_killed_with_a_request_open_gives_its_lines_back();
    test_a_request_nobody_reads_cannot_fill_the_shared_ring();
    test_the_request_helper_refuses_when_the_output_values_do_not_fit();
    return t_report("test_gpio_v2");
}
