/*
 * /sys: the attribute engine (vfs_attrfs.c) and the power_supply / backlight tree
 * (vfs_sysfs.c), compiled from the shipped sources over stub providers. The backend is
 * driven the way the dispatch drives it: a path below the mount point, a handle, reads of
 * rendered text.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "tassert.h"
#include "duneos/sd_ioctl.h"
#include "duneos/vfs.h"
#include "vfs_sysfs.h"

static sdctl_info_t g_card;
void duneos_vfs_sd_info(struct sdctl_info *out) { *out = g_card; }

static duneos_power_supply_t g_ps = { .present = 1, .status = DUNEOS_PS_CHARGING,
                                      .capacity = 87, .voltage_uv = 3912000 };
static uint32_t              g_level = 70;
static uint32_t              g_set_calls;
static uint32_t              g_last_set;

static int ps_get(duneos_power_supply_t *out) { *out = g_ps; return 0; }
static int bl_get(uint32_t *v) { *v = g_level; return 0; }
static int bl_set(uint32_t v) { g_last_set = v; g_set_calls++; g_level = v; return 0; }

static const duneos_power_supply_ops_t g_ps_ops = { .get = ps_get };
static const duneos_backlight_ops_t    g_bl_ops = { .max = 100, .get = bl_get, .set = bl_set };

/* The previous boot's log: two pieces, each rendered whatever the size of the reads. */
static bool g_prev;
bool klog_prev_boot(void) { return g_prev; }
bool klog_launches;
size_t klog_prev_boot_piece(uint32_t *at, char *buf, size_t n)
{
    static const char *const piece[] = { "[    1.000000] a: ", "text\n" };
    if (*at >= 6) return 0;
    snprintf(buf, n, "%s", piece[*at % 2]);
    ++*at;
    return strlen(buf);
}

#define BE   duneos_sysfs_backend
#define CTX  duneos_sysfs_fs()
#define PS   "/class/power_supply/battery/"
#define BL   "/class/backlight/backlight0/"

static int cat(const char *path, char *buf, size_t n)
{
    int h = BE.open(CTX, path, O_RDONLY, 0);
    if (h < 0) return h;
    ssize_t got = BE.read(CTX, h, buf, n - 1);
    BE.close(CTX, h);
    if (got < 0) return (int)got;
    buf[got] = '\0';
    return (int)got;
}

static int write_text(const char *path, const char *text)
{
    int h = BE.open(CTX, path, O_WRONLY, 0);
    if (h < 0) return h;
    ssize_t rc = BE.write(CTX, h, text, strlen(text));
    BE.close(CTX, h);
    return (int)rc;
}

static int list(const char *dir, char names[][32], int max)
{
    int   err = 0;
    void *d   = BE.opendir(CTX, dir, &err);
    if (!d) return -err;
    int n = 0;
    struct dirent *e;
    while ((e = BE.readdir(CTX, d)) != NULL && n < max) {
        strncpy(names[n], e->d_name, 31);
        names[n][31] = '\0';
        n++;
    }
    BE.closedir(CTX, d);
    return n;
}

static void test_before_any_provider(void)
{
    char buf[64];
    CHECK_INT(cat(PS "capacity", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat(BL "brightness", buf, sizeof(buf)), -ENOENT);
    char names[8][32];
    CHECK_INT(list("/class/power_supply", names, 8), 0);
    CHECK_INT(list("/class/backlight", names, 8), 0);
}

static void test_power_supply_reads(void)
{
    char buf[64];
    CHECK_INT(cat(PS "capacity", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "87\n");
    CHECK_INT(cat(PS "voltage_now", buf, sizeof(buf)), 8);
    CHECK_STR(buf, "3912000\n");
    CHECK_INT(cat(PS "status", buf, sizeof(buf)), 9);
    CHECK_STR(buf, "Charging\n");
    CHECK_INT(cat(PS "present", buf, sizeof(buf)), 2);
    CHECK_STR(buf, "1\n");
    CHECK_INT(cat(PS "type", buf, sizeof(buf)), 8);
    CHECK_STR(buf, "Battery\n");

    g_ps.status = DUNEOS_PS_DISCHARGING;
    CHECK_INT(cat(PS "status", buf, sizeof(buf)) > 0, 1);
    CHECK_STR(buf, "Discharging\n");
    g_ps.status = DUNEOS_PS_FULL;
    CHECK_INT(cat(PS "status", buf, sizeof(buf)) > 0, 1);
    CHECK_STR(buf, "Full\n");
    g_ps.status = DUNEOS_PS_CHARGING;
}

static void test_a_short_buffer_reads_the_rest_next(void)
{
    int h = BE.open(CTX, PS "voltage_now", O_RDONLY, 0);
    CHECK(h >= 0);
    char a[4] = { 0 }, b[16] = { 0 };
    CHECK_INT(BE.read(CTX, h, a, 3), 3);
    CHECK_STR(a, "391");
    CHECK_INT(BE.read(CTX, h, b, sizeof(b)), 5);
    CHECK_STR(b, "2000\n");
    CHECK_INT(BE.read(CTX, h, b, sizeof(b)), 0);
    CHECK_INT(BE.lseek(CTX, h, 0, SEEK_SET), 0);
    CHECK_INT(BE.read(CTX, h, b, sizeof(b)), 8);
    CHECK_INT(BE.lseek(CTX, h, 4, SEEK_SET), -ESPIPE);
    BE.close(CTX, h);
}

static void test_a_value_that_shrinks_between_partial_reads_ends_the_line(void)
{
    int h = BE.open(CTX, PS "voltage_now", O_RDONLY, 0);
    CHECK(h >= 0);
    char a[4] = { 0 };
    CHECK_INT(BE.read(CTX, h, a, 3), 3);

    uint32_t was = g_ps.voltage_uv;
    g_ps.voltage_uv = 5;                       /* renders "5\n", shorter than the 3 bytes taken */
    char b[16];
    memset(b, 0x7e, sizeof(b));
    CHECK_INT(BE.read(CTX, h, b, sizeof(b)), 0);
    CHECK_INT((unsigned char)b[0], 0x7e);      /* nothing was copied */
    BE.close(CTX, h);
    g_ps.voltage_uv = was;
}

static void test_read_only_attributes_refuse_writes(void)
{
    CHECK_INT(write_text(PS "capacity", "40\n"), -EACCES);
    CHECK_INT(BE.open(CTX, PS "type", O_WRONLY, 0), -EACCES);
    CHECK_INT(BE.open(CTX, BL "max_brightness", O_WRONLY, 0), -EACCES);
    CHECK_INT(BE.open(CTX, BL "actual_brightness", O_RDWR, 0), -EACCES);
    CHECK_INT(BE.open(CTX, "/class", O_WRONLY, 0), -EISDIR);
    /* A shell redirection opens with O_CREAT|O_TRUNC: neither means anything here. */
    int h = BE.open(CTX, BL "brightness", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    CHECK(h >= 0);
    BE.close(CTX, h);
}

static void test_backlight(void)
{
    char buf[64];
    CHECK_INT(cat(BL "max_brightness", buf, sizeof(buf)), 4);
    CHECK_STR(buf, "100\n");
    CHECK_INT(cat(BL "brightness", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "70\n");

    CHECK_INT(write_text(BL "brightness", "40\n"), 3);
    CHECK_INT(g_set_calls, 1);
    CHECK_INT(g_last_set, 40);
    CHECK_INT(cat(BL "actual_brightness", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "40\n");

    CHECK_INT(write_text(BL "brightness", "120\n"), -EINVAL);
    CHECK_INT(write_text(BL "brightness", "101"), -EINVAL);
    CHECK_INT(write_text(BL "brightness", "-5"), -EINVAL);
    CHECK_INT(write_text(BL "brightness", "forty"), -EINVAL);
    CHECK_INT(write_text(BL "brightness", ""), -EINVAL);
    CHECK_INT(g_set_calls, 1);
    CHECK_INT(write_text(BL "brightness", "100"), 3);
    CHECK_INT(write_text(BL "brightness", "0\n"), 2);
    CHECK_INT(g_last_set, 0);
}

static void test_directories(void)
{
    char names[8][32];
    CHECK_INT(list("/class/power_supply", names, 8), 1);
    CHECK_STR(names[0], "battery");
    CHECK_INT(list("/class/power_supply/", names, 8), 1);
    CHECK_INT(list("/class", names, 8), 2);
    CHECK_STR(names[0], "power_supply");
    CHECK_STR(names[1], "backlight");
    CHECK_INT(list("/class/power_supply/battery", names, 8), 5);
    CHECK_STR(names[0], "type");
    CHECK_INT(list("/class/backlight/backlight0", names, 8), 3);
    CHECK_INT(list("/", names, 8), 4);
    CHECK_STR(names[0], "class");
    CHECK_STR(names[1], "block");
    CHECK_STR(names[2], "fs");
    CHECK_STR(names[3], "module");
    CHECK_INT(list("", names, 8), 4);

    int err = 0;
    CHECK(BE.opendir(CTX, "/class/net", &err) == NULL);
    CHECK_INT(err, ENOENT);
    CHECK(BE.opendir(CTX, PS "capacity", &err) == NULL);
    CHECK_INT(err, ENOTDIR);

    struct stat st;
    CHECK_INT(BE.stat(CTX, "/class/power_supply", &st), 0);
    CHECK(S_ISDIR(st.st_mode));
    CHECK_INT(BE.stat(CTX, PS "capacity", &st), 0);
    CHECK(S_ISREG(st.st_mode));
    CHECK_INT(st.st_mode & 0222, 0222 & 0644);
    CHECK_INT(BE.stat(CTX, BL "max_brightness", &st), 0);
    CHECK_INT(st.st_mode & 0222, 0);
}

static void expect(const char *path, const char *want)
{
    char buf[64];
    CHECK(cat(path, buf, sizeof(buf)) > 0);
    CHECK_STR(buf, want);
}

static void test_the_switch_of_the_launch_lines(void)
{
    static const char *const p = "/module/supervisor/parameters/log_launches";
    static const struct { const char *text; int rc; const char *shown; } k[] = {
        { "1\n", 0, "Y\n" }, { "2", -EINVAL, "Y\n" }, { "", -EINVAL, "Y\n" }, { "yes", -EINVAL, "Y\n" },
        { "N", 0, "N\n" }, { "y\n", 0, "Y\n" }, { "0", 0, "N\n" },
    };
    expect(p, "N\n");
    for (unsigned i = 0; i < sizeof(k) / sizeof(k[0]); i++) {
        int fd = BE.open(CTX, p, O_WRONLY, 0);
        CHECK(fd >= 0);
        ssize_t n = BE.write(CTX, fd, k[i].text, strlen(k[i].text));
        CHECK_INT((int)n, k[i].rc ? k[i].rc : (int)strlen(k[i].text));
        BE.close(CTX, fd);
        expect(p, k[i].shown);
        CHECK(klog_launches == (k[i].shown[0] == 'Y'));
    }
}

static void test_disks(void)
{
    char names[8][32], buf[32];
    memset(&g_card, 0, sizeof(g_card));
    CHECK_INT(list("/block", names, 8), 2);
    CHECK_STR(names[1], "mtdblock1");
    CHECK_INT(list("/block/mtdblock1", names, 8), 4);
    expect("/block/mtdblock0/size", "48\n");
    expect("/block/mtdblock1/size", "2048\n");
    expect("/block/mtdblock1/dev", "31:1\n");
    expect("/block/mtdblock1/ro", "0\n");
    CHECK_INT(cat("/block/mmcblk0/size", buf, sizeof(buf)), -ENOENT);

    g_card.card_bytes = 31914983424ull;
    snprintf(g_card.card_name, sizeof(g_card.card_name), "SD32G");
    CHECK_INT(list("/block", names, 8), 3);
    CHECK_STR(names[2], "mmcblk0");
    CHECK_INT(list("/block/mmcblk0", names, 8), 6);
    CHECK_INT(list("/block/mmcblk0/mmcblk0p1", names, 8), 4);
    expect("/block/mmcblk0/size", "62333952\n");
    expect("/block/mmcblk0/dev", "179:0\n");
    expect("/block/mmcblk0/removable", "0\n");
    expect("/block/mmcblk0/device/name", "SD32G\n");
    expect("/block/mmcblk0/ro", "0\n");
    expect("/block/mmcblk0/mmcblk0p1/dev", "179:1\n");
    expect("/block/mmcblk0/mmcblk0p1/size", "62333952\n");
    g_card.fs_total = 512000;
    g_card.health = SDCTL_HEALTH_WP_GROUP;
    expect("/block/mmcblk0/mmcblk0p1/size", "1000\n");
    expect("/block/mmcblk0/ro", "0\n");
    g_card.health = SDCTL_HEALTH_WP_TEMP;
    expect("/block/mmcblk0/ro", "1\n");
    CHECK_INT(BE.open(CTX, "/block/mmcblk0/ro", O_WRONLY, 0), -EACCES);
    memset(&g_card, 0, sizeof(g_card));
}

static void test_the_previous_boots_log(void)
{
    static const char want[] = "[    1.000000] a: text\n[    1.000000] a: text\n[    1.000000] a: text\n";
    char names[8][32], buf[128];
    CHECK_INT(list("/fs/pstore", names, 8), 0);
    CHECK_INT(cat("/fs/pstore/console-ramoops-0", buf, sizeof(buf)), -ENOENT);

    g_prev = true;
    CHECK_INT(list("/fs/pstore", names, 8), 1);
    CHECK_STR(names[0], "console-ramoops-0");
    CHECK_INT(cat("/fs/pstore/console-ramoops-0", buf, sizeof(buf)), (int)sizeof(want) - 1);
    CHECK_STR(buf, want);

    int h = BE.open(CTX, "/fs/pstore/console-ramoops-0", O_RDONLY, 0);
    for (int pass = 0; pass < 2; pass++) {
        size_t len = 0;
        ssize_t got;
        while ((got = BE.read(CTX, h, buf + len, 5)) > 0) len += (size_t)got;
        buf[len] = '\0';
        CHECK_STR(buf, want);
        CHECK_INT(BE.lseek(CTX, h, 0, SEEK_SET), 0);
    }
    BE.close(CTX, h);
    CHECK_INT(BE.open(CTX, "/fs/pstore/console-ramoops-0", O_WRONLY, 0), -EACCES);
    g_prev = false;
}

static void test_unknown_paths_are_enoent(void)
{
    char buf[16];
    CHECK_INT(cat("/class/net/eth0/address", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat(PS "health", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat("/kernel", buf, sizeof(buf)), -ENOENT);
    CHECK_INT(cat(PS "capacity/x", buf, sizeof(buf)), -ENOENT);
    struct stat st;
    CHECK_INT(BE.stat(CTX, "/nope", &st), -ENOENT);
}

static void test_handle_table_is_bounded(void)
{
    int h[ATTRFS_HANDLES + 1];
    for (int i = 0; i < ATTRFS_HANDLES; i++) {
        h[i] = BE.open(CTX, PS "capacity", O_RDONLY, 0);
        CHECK(h[i] >= 0);
    }
    CHECK_INT(BE.open(CTX, PS "capacity", O_RDONLY, 0), -ENFILE);
    CHECK_INT(BE.close(CTX, h[0]), 0);
    CHECK_INT(BE.close(CTX, h[0]), -EBADF);
    int again = BE.open(CTX, PS "capacity", O_RDONLY, 0);
    CHECK(again >= 0);
    BE.close(CTX, again);
    for (int i = 1; i < ATTRFS_HANDLES; i++) BE.close(CTX, h[i]);
}

/* A gauge in userspace: no ops, the daemon writes the attributes. */
static void test_userspace_gauge_store(void)
{
    duneos_sysfs_power_supply_register(NULL);
    char buf[32];
    CHECK_INT(cat(PS "capacity", buf, sizeof(buf)), -ENOENT);

    duneos_sysfs_power_supply_userspace();
    CHECK_INT(cat(PS "present", buf, sizeof(buf)), 2);
    CHECK_STR(buf, "0\n");
    CHECK_INT(cat(PS "status", buf, sizeof(buf)) > 0, 1);
    CHECK_STR(buf, "Unknown\n");

    CHECK_INT(write_text(PS "present", "1\n"), 2);
    CHECK_INT(write_text(PS "capacity", "64\n"), 3);
    CHECK_INT(write_text(PS "voltage_now", "3777000\n"), 8);
    CHECK_INT(write_text(PS "status", "Full\n"), 5);
    CHECK_INT(cat(PS "capacity", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "64\n");
    CHECK_INT(cat(PS "voltage_now", buf, sizeof(buf)), 8);
    CHECK_STR(buf, "3777000\n");
    CHECK_INT(cat(PS "status", buf, sizeof(buf)) > 0, 1);
    CHECK_STR(buf, "Full\n");

    CHECK_INT(write_text(PS "capacity", "101"), -EINVAL);
    CHECK_INT(write_text(PS "status", "Exploding"), -EINVAL);
    CHECK_INT(write_text(PS "present", "2"), -EINVAL);
    CHECK_INT(cat(PS "capacity", buf, sizeof(buf)), 3);
    CHECK_STR(buf, "64\n");
}

int main(void)
{
    test_before_any_provider();

    duneos_sysfs_power_supply_register(&g_ps_ops);
    duneos_sysfs_backlight_register(&g_bl_ops);

    test_power_supply_reads();
    test_a_short_buffer_reads_the_rest_next();
    test_a_value_that_shrinks_between_partial_reads_ends_the_line();
    test_read_only_attributes_refuse_writes();
    test_backlight();
    test_directories();
    test_disks();
    test_the_switch_of_the_launch_lines();
    test_the_previous_boots_log();
    test_unknown_paths_are_enoent();
    test_handle_table_is_bounded();
    test_userspace_gauge_store();
    return t_report("test_sysattr");
}
