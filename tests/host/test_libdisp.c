/*
 * SHOTS-01: libdisp mirrors panel writes to /dev/shot0 while a capture is armed.
 * Compiles the SHIPPED sdk/display/libdisp.c; open/ioctl/write/close and the chip
 * ops are replaced by recording stubs.
 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>

#include "tassert.h"

#define open   t_open
#define ioctl  t_ioctl
#define write  t_write
#define close  t_close

static int  t_open(const char *path, int flags, ...);
static int  t_ioctl(int fd, unsigned long req, ...);
static long t_write(int fd, const void *buf, unsigned long n);
static int  t_close(int fd);

#include "../../sdk/display/libdisp.c"

#define SHOT_FD 9

static int      s_node_present;
static int      s_armed;
static int      s_opens, s_closes, s_chip_writes, s_set_areas, s_node_writes;
static shot_area_t s_area;
static unsigned long s_last_len;

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strcmp(path, "/dev/shot0") != 0) return -1;
    s_opens++;
    if (!s_node_present) { errno = EACCES; return -1; }
    return SHOT_FD;
}

static int t_ioctl(int fd, unsigned long req, ...)
{
    va_list ap;
    va_start(ap, req);
    void *arg = va_arg(ap, void *);
    va_end(ap);
    if (fd != SHOT_FD) return -1;
    if (req == SHOT_GET_STATE) {
        *(uint32_t *)arg = (uint32_t)s_armed;
        return 0;
    }
    if (req == SHOT_SET_AREA) {
        s_area = *(shot_area_t *)arg;
        s_set_areas++;
        return 0;
    }
    return -1;
}

static long t_write(int fd, const void *buf, unsigned long n)
{
    (void)buf;
    if (fd != SHOT_FD) return -1;
    s_node_writes++;
    s_last_len = n;
    return (long)n;
}

static int t_close(int fd)
{
    if (fd == SHOT_FD) s_closes++;
    return 0;
}

static disp_ctx_t *chip_open(void)                   { return (disp_ctx_t *)1; }
static uint16_t    chip_dim(const disp_ctx_t *c)     { (void)c; return 240; }
static void chip_write(disp_ctx_t *c, uint16_t x, uint16_t y, uint16_t w,
                       uint16_t h, const uint16_t *p)
{
    (void)c; (void)x; (void)y; (void)w; (void)h; (void)p;
    s_chip_writes++;
}
static void chip_close(disp_ctx_t *c)                { (void)c; }

const disp_backend_ops_t duneos_disp_ops = {
    .open = chip_open, .width = chip_dim, .height = chip_dim,
    .write_area = chip_write, .close = chip_close,
};

static void reset(void)
{
    s_node_present = 1; s_armed = 0;
    s_opens = s_closes = s_chip_writes = s_set_areas = s_node_writes = 0;
    s_last_len = 0;
}

int main(void)
{
    static uint16_t px[40 * 10];

    reset();
    s_node_present = 0;
    disp_ctx_t *c = disp_open();
    s_armed = 1;
    disp_write_area(c, 0, 0, 40, 10, px);
    CHECK_INT(s_chip_writes, 1);
    CHECK_INT(s_set_areas, 0);
    CHECK_INT(s_node_writes, 0);
    disp_close(c);
    CHECK_INT(s_closes, 0);

    reset();
    c = disp_open();
    CHECK_INT(s_opens, 1);
    disp_write_area(c, 5, 6, 40, 10, px);
    CHECK_INT(s_chip_writes, 1);
    CHECK_INT(s_set_areas, 0);
    CHECK_INT(s_node_writes, 0);

    s_armed = 1;
    disp_write_area(c, 5, 6, 40, 10, px);
    CHECK_INT(s_chip_writes, 2);
    CHECK_INT(s_set_areas, 1);
    CHECK_INT(s_node_writes, 1);
    CHECK_INT(s_last_len, 40 * 10 * 2);
    CHECK(s_area.x == 5 && s_area.y == 6 && s_area.w == 40 && s_area.h == 10);

    disp_write_area(c, 0, 0, 1, 1, px);
    CHECK_INT(s_node_writes, 2);
    CHECK_INT(s_last_len, 2);

    disp_close(c);
    CHECK_INT(s_closes, 1);

    return t_report("test_libdisp");
}
