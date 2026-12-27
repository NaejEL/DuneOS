/*
 * kernel/duneos_kernel/src/fs_perm.c — the call-time filesystem decision
 * (PERM-01 FS_WRITE, PERM-02 FS_READ and device bits), compiled from the
 * shipped source. The O_* values are the host's on both sides of the call,
 * so the flag cases hold for the target's values too.
 *
 * PERM-01 cases whose perms granted nothing but FS_WRITE (or nothing at all)
 * for a read-mode open or a device node now also grant the FS_READ or device
 * bit ADR 047 requires; every expected result is unchanged. ADR 047's own
 * cases follow them. PERM-03 made unmatched device names fail-closed, so the
 * "/dev/..x" cases moved out of the exempt table.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/abi.h"
#include "duneos/fs_perm.h"
#include "tassert.h"

#define W DUNEOS_PERM_FS_WRITE
#define R DUNEOS_PERM_FS_READ
#define ALL_BUT_W (~DUNEOS_PERM_FS_WRITE)
#define ALL_BUT_R (~DUNEOS_PERM_FS_READ)

static void check_case(uint32_t perms, duneos_fs_op_t op, const char *path,
                       int flags, int want, const char *what)
{
    int got = duneos_fs_perm_check(perms, op, path, flags);
    if (got != want)
        fprintf(stderr, "  case: %s %s perms=0x%x flags=0x%x\n", what,
                path ? path : "(null)", (unsigned)perms, (unsigned)flags);
    CHECK_INT(got, want);
}

/* ----- PERM-01 ----------------------------------------------------------- */

static void test_path_ops(void)
{
    static const duneos_fs_op_t ops[] = {
        DUNEOS_FS_OP_UNLINK, DUNEOS_FS_OP_RENAME,
        DUNEOS_FS_OP_MKDIR,  DUNEOS_FS_OP_RMDIR,
    };
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++) {
        const char *n = duneos_fs_op_name(ops[i]);
        check_case(W, ops[i], "/data/a", 0, 0, n);
        check_case(W | DUNEOS_PERM_FS_READ, ops[i], "/sd/a", 0, 0, n);
        check_case(0, ops[i], "/data/a", 0, -EACCES, n);
        check_case(ALL_BUT_W, ops[i], "/tmp/a", 0, -EACCES, n);
        /* The /dev/ exemption is for open only. */
        check_case(0, ops[i], "/dev/gpiochip0", 0, -EACCES, n);
        check_case(0, ops[i], NULL, 0, -EACCES, n);
    }
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_OPEN), "open");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_UNLINK), "unlink");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_RENAME), "rename");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_MKDIR), "mkdir");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_RMDIR), "rmdir");
}

static void test_open_flags(void)
{
    static const struct { int flags; const char *what; } writes[] = {
        { O_WRONLY,                     "O_WRONLY" },
        { O_RDWR,                       "O_RDWR" },
        { O_RDONLY | O_CREAT,           "O_CREAT" },
        { O_RDONLY | O_TRUNC,           "O_TRUNC" },
        { O_RDONLY | O_APPEND,          "O_APPEND" },
        { O_WRONLY | O_CREAT | O_TRUNC, "O_WRONLY|O_CREAT|O_TRUNC" },
        { O_RDWR | O_APPEND,            "O_RDWR|O_APPEND" },
    };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
        check_case(0, DUNEOS_FS_OP_OPEN, "/data/a", writes[i].flags, -EACCES,
                   writes[i].what);
        check_case(ALL_BUT_W, DUNEOS_FS_OP_OPEN, "/sd/a", writes[i].flags,
                   -EACCES, writes[i].what);
        check_case(W | R, DUNEOS_FS_OP_OPEN, "/data/a", writes[i].flags, 0,
                   writes[i].what);
    }

    check_case(R, DUNEOS_FS_OP_OPEN, "/data/a", O_RDONLY, 0, "O_RDONLY, FS_READ");
    check_case(W | R, DUNEOS_FS_OP_OPEN, "/data/a", O_RDONLY, 0,
               "O_RDONLY, FS_READ|FS_WRITE");
    check_case(R, DUNEOS_FS_OP_OPEN, "/tmp/x", O_RDONLY | O_NONBLOCK, 0,
               "O_RDONLY|O_NONBLOCK");
    check_case(R, DUNEOS_FS_OP_OPEN, NULL, O_RDONLY, 0, "O_RDONLY, NULL path");
    check_case(0, DUNEOS_FS_OP_OPEN, "/tmp/x", O_WRONLY | O_CREAT, -EACCES,
               "/tmp/x O_WRONLY|O_CREAT");
}

static void test_dev_exemption(void)
{
    static const struct { const char *path; uint32_t bit; } exempt[] = {
        { "/dev/gpiochip0",    DUNEOS_PERM_GPIO },
        { "/dev/i2c-0",        DUNEOS_PERM_I2C },
        { "/dev/ttyGS0",       DUNEOS_PERM_UART },
        { "/dev/kmsg",         0 },
        { "/dev/fb0",          DUNEOS_PERM_FB },
        { "/dev/input/event0", DUNEOS_PERM_INPUT },
        { "/dev/./ttyS0",      DUNEOS_PERM_UART },
        { "/dev/null",         0 },
    };
    for (size_t i = 0; i < sizeof(exempt) / sizeof(exempt[0]); i++) {
        check_case(exempt[i].bit, DUNEOS_FS_OP_OPEN, exempt[i].path, O_RDWR, 0,
                   exempt[i].path);
        check_case(exempt[i].bit, DUNEOS_FS_OP_OPEN, exempt[i].path,
                   O_WRONLY | O_CREAT, 0, exempt[i].path);
    }

    static const char *not_exempt[] = {
        "/devx/a", "/dev", "/dev/../data/a", "/dev/..", "/dev/a/../../data/a",
        "/dev//..", "dev/gpiochip0", "./dev/gpiochip0", "//dev/gpiochip0",
        "/DEV/gpiochip0", "/data/dev/x", "",
    };
    for (size_t i = 0; i < sizeof(not_exempt) / sizeof(not_exempt[0]); i++)
        check_case(0, DUNEOS_FS_OP_OPEN, not_exempt[i], O_WRONLY, -EACCES,
                   not_exempt[i]);
    check_case(0, DUNEOS_FS_OP_OPEN, NULL, O_WRONLY, -EACCES, "NULL path");

    /* The retired names have no row: no alias is left behind (fail-closed). */
    static const char *retired[] = { "/dev/ttyUSB0", "/dev/klog" };
    for (size_t i = 0; i < sizeof(retired) / sizeof(retired[0]); i++)
        CHECK(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, retired[i], O_RDWR) ==
              DUNEOS_FS_PERM_UNMAPPED);

    /* "..x" is not a ".." component: these are device paths, so stat is
     * free, and open is refused as an unmapped node rather than for FS bits. */
    static const char *dotted[] = { "/dev/..x", "/dev/x.." };
    for (size_t i = 0; i < sizeof(dotted) / sizeof(dotted[0]); i++) {
        check_case(0, DUNEOS_FS_OP_STAT, dotted[i], 0, 0, dotted[i]);
        CHECK(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, dotted[i], O_RDWR) ==
              DUNEOS_FS_PERM_UNMAPPED);
    }
}

/* ----- PERM-02: FS_READ (ADR 047) ---------------------------------------- */

static void test_fs_read(void)
{
    static const char *paths[] = {
        "/data/a", "/sd/a", "/tmp/a", "/bin/x.dap", "a", "/devx/a",
    };
    static const duneos_fs_op_t reads[] = {
        DUNEOS_FS_OP_STAT, DUNEOS_FS_OP_OPENDIR,
    };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        const char *p = paths[i];

        check_case(ALL_BUT_R, DUNEOS_FS_OP_OPEN, p, O_RDONLY, -EACCES, "O_RDONLY");
        check_case(R, DUNEOS_FS_OP_OPEN, p, O_RDONLY, 0, "O_RDONLY");
        for (size_t j = 0; j < sizeof(reads) / sizeof(reads[0]); j++) {
            const char *n = duneos_fs_op_name(reads[j]);
            check_case(ALL_BUT_R, reads[j], p, 0, -EACCES, n);
            check_case(R, reads[j], p, 0, 0, n);
            check_case(W, reads[j], p, 0, -EACCES, n);
        }

        check_case(W, DUNEOS_FS_OP_OPEN, p, O_RDONLY, -EACCES, "O_RDONLY, FS_WRITE");
        check_case(W, DUNEOS_FS_OP_OPEN, p, O_WRONLY | O_CREAT, 0,
                   "O_WRONLY|O_CREAT, FS_WRITE");
        check_case(R, DUNEOS_FS_OP_OPEN, p, O_WRONLY | O_CREAT, -EACCES,
                   "O_WRONLY|O_CREAT, FS_READ");

        check_case(0, DUNEOS_FS_OP_OPEN, p, O_RDWR, -EACCES, "O_RDWR, 0");
        check_case(R, DUNEOS_FS_OP_OPEN, p, O_RDWR, -EACCES, "O_RDWR, FS_READ");
        check_case(W, DUNEOS_FS_OP_OPEN, p, O_RDWR, -EACCES, "O_RDWR, FS_WRITE");
        check_case(R | W, DUNEOS_FS_OP_OPEN, p, O_RDWR, 0, "O_RDWR, both");
    }

    check_case(0, DUNEOS_FS_OP_OPEN, "/dev/../data/a", O_RDONLY, -EACCES,
               "/dev/.. read-open");
    check_case(0, DUNEOS_FS_OP_STAT, "/dev/../data/a", 0, -EACCES, "/dev/.. stat");
    check_case(0, DUNEOS_FS_OP_OPENDIR, "/dev/../data/a", 0, -EACCES,
               "/dev/.. opendir");
    check_case(0, DUNEOS_FS_OP_STAT, NULL, 0, -EACCES, "stat NULL");
    check_case(0, DUNEOS_FS_OP_OPENDIR, "/", 0, -EACCES, "opendir /");
}

/* ----- PERM-02: device nodes (ADR 047) ----------------------------------- */

static void test_dev_nodes(void)
{
    static const struct { const char *name; uint32_t bit; } nodes[] = {
        { "null",         0 },
        { "zero",         0 },
        { "kmsg",         0 },
        { "shellpipe",    0 },
        { "ttyS0",        DUNEOS_PERM_UART },
        { "ttyS1",        DUNEOS_PERM_UART },
        { "ttyGS0",       DUNEOS_PERM_UART },
        { "usbserjtag",   DUNEOS_PERM_UART },
        { "gpiochip0",    DUNEOS_PERM_GPIO },
        { "gpiochip1",    DUNEOS_PERM_GPIO },
        { "gpio-line",    DUNEOS_PERM_GPIO },
        { "lirc0",        DUNEOS_PERM_GPIO },
        { "lirc1",        DUNEOS_PERM_GPIO },
        { "ledstrip0",    DUNEOS_PERM_GPIO },
        { "ledstrip1",    DUNEOS_PERM_GPIO },
        { "i2c-0",        DUNEOS_PERM_I2C },
        { "spidev1.0",    DUNEOS_PERM_SPI },
        { "spidev2.13",   DUNEOS_PERM_SPI },
        { "fb0",          DUNEOS_PERM_FB },
        { "shot0",        DUNEOS_PERM_FB },
        { "input/event0", DUNEOS_PERM_INPUT },
        { "eth0",         DUNEOS_PERM_NET },
        { "raw80211",     DUNEOS_PERM_NET_RAW },
        { "dsp",          DUNEOS_PERM_AUDIO },
        { "logic0",       0 },
        { "sdctl",        DUNEOS_PERM_FS_READ },
        { "power",        DUNEOS_PERM_POWER },
        { "companion0",   DUNEOS_PERM_FIRMWARE },
        { "companion3",   DUNEOS_PERM_FIRMWARE },
    };
    static const int modes[] = { O_RDONLY, O_RDWR };

    for (size_t i = 0; i < sizeof(nodes) / sizeof(nodes[0]); i++) {
        char path[32];
        snprintf(path, sizeof(path), "/dev/%s", nodes[i].name);
        uint32_t bit = nodes[i].bit;
        for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
            int f = modes[m];
            check_case(0, DUNEOS_FS_OP_OPEN, path, f, bit ? -EACCES : 0,
                       "perms 0");
            check_case(bit, DUNEOS_FS_OP_OPEN, path, f, 0, "own bit");
            if (bit)
                check_case(~bit, DUNEOS_FS_OP_OPEN, path, f, -EACCES,
                           "all but own bit");
            CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, path, f), bit);
        }
    }

    /* AUDIO-01: playback opens O_WRONLY; the bit does not depend on it. */
    static const int dsp_flags[] = { O_RDONLY, O_WRONLY, O_RDWR,
                                     O_WRONLY | O_CREAT | O_TRUNC, O_WRONLY | O_APPEND };
    for (size_t i = 0; i < sizeof(dsp_flags) / sizeof(dsp_flags[0]); i++) {
        CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, "/dev/dsp", dsp_flags[i]),
                  DUNEOS_PERM_AUDIO);
        check_case(DUNEOS_PERM_AUDIO, DUNEOS_FS_OP_OPEN, "/dev/dsp", dsp_flags[i], 0,
                   "dsp, AUDIO only");
        check_case(R | W, DUNEOS_FS_OP_OPEN, "/dev/dsp", dsp_flags[i], -EACCES,
                   "dsp, FS bits only");
    }

    static const char *dirs[] = { "/dev", "/dev/", "/dev/input" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        check_case(0, DUNEOS_FS_OP_STAT, dirs[i], 0, 0, "stat /dev");
        check_case(0, DUNEOS_FS_OP_OPENDIR, dirs[i], 0, 0, "opendir /dev");
    }
    check_case(0, DUNEOS_FS_OP_STAT, "/dev/gpiochip0", 0, 0, "stat node");

    check_case(R | W, DUNEOS_FS_OP_OPEN, "/dev/gpiochip0", O_RDWR, -EACCES,
               "FS bits do not open a device");

    /* Spellings the VFS may resolve to the same node get the same bit. */
    static const char *aliases[] = {
        "/dev//gpiochip0", "/dev/./gpiochip0", "/dev/gpiochip0/",
        "/dev/gpiochip0/x",
    };
    for (size_t i = 0; i < sizeof(aliases) / sizeof(aliases[0]); i++) {
        check_case(0, DUNEOS_FS_OP_OPEN, aliases[i], O_RDWR, -EACCES, "alias");
        check_case(DUNEOS_PERM_GPIO, DUNEOS_FS_OP_OPEN, aliases[i], O_RDWR, 0,
                   "alias");
    }
    /* PERM-03: fail-closed, a manifest holding every bit is still refused. */
    static const char *unmatched[] = {
        "/dev/gpiochip", "/dev/gpiochipx", "/dev/spi1", "/dev/spidev", "/dev/spidev1", "/dev/spidev.0",
        "/dev/spidev1.0x", "/dev/spidev1.", "/dev/spidev1.0.0", "/dev/fbx", "/dev/eth",
        "/dev/inputs", "/dev/raw80211x", "/dev/uart0", "/dev/uart1", "/dev/ttyS", "/dev/ttySx", "/dev/ttyS0x",
        "/dev/net/tap", "/dev/disp0", "/dev/consolex", "/dev/uartx",
        "/dev/logic1", "/dev/nullx", "/dev/", "/dev/.", "/dev/dsp0",
        "/dev/dspx", "/dev/pcm", "/dev/audio",
        "/dev/lirc", "/dev/lircx", "/dev/ledstrip", "/dev/ledstripx","/dev/sdctl0", "/dev/sdctlx", "/dev/sdctl-1",
        "/dev/shot", "/dev/shotx", "/dev/shot-1",
        "/dev/power0", "/dev/powerx", "/dev/pwr",
        "/dev/companion", "/dev/companionx", "/dev/companion-1", "/dev/companion0.1",
    };
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(unmatched[0]); i++) {
        const char *p = unmatched[i];
        for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
            check_case(0xFFFFFFFFu, DUNEOS_FS_OP_OPEN, p, modes[m], -EACCES,
                       "unmatched, every bit");
            check_case(0, DUNEOS_FS_OP_OPEN, p, modes[m], -EACCES,
                       "unmatched, perms 0");
            CHECK(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, p, modes[m]) ==
                  DUNEOS_FS_PERM_UNMAPPED);
        }
        check_case(0xFFFFFFFFu, DUNEOS_FS_OP_OPEN, p, O_WRONLY | O_CREAT,
                   -EACCES, "unmatched, O_CREAT");
        check_case(0, DUNEOS_FS_OP_STAT, p, 0, 0, "unmatched stat");
        check_case(0, DUNEOS_FS_OP_OPENDIR, p, 0, 0, "unmatched opendir");
    }

    /* SETTINGS-05: FS_READ opens the card's control node, FS_WRITE alone does
     * not; the actions ask for FS_WRITE themselves at call time. */
    check_case(R, DUNEOS_FS_OP_OPEN, "/dev/sdctl", O_RDWR, 0, "sdctl, FS_READ");
    check_case(W, DUNEOS_FS_OP_OPEN, "/dev/sdctl", O_RDWR, -EACCES, "sdctl, FS_WRITE only");
    /* PORT-P4-10: the companion firmware node asks for FIRMWARE alone: the file permissions do
     * not open it, and FIRMWARE does not open files. */
    check_case(R | W, DUNEOS_FS_OP_OPEN, "/dev/companion0", O_RDWR, -EACCES,
               "companion0, file bits only");
    check_case(DUNEOS_PERM_FIRMWARE, DUNEOS_FS_OP_OPEN, "/dev/companion0", O_RDWR, 0,
               "companion0, FIRMWARE");
    check_case(DUNEOS_PERM_FIRMWARE, DUNEOS_FS_OP_OPEN, "/data/x", O_RDONLY, -EACCES,
               "FIRMWARE is not FS_READ");
    check_case(R, DUNEOS_FS_OP_MKDIR, "/sd", 0, -EACCES, "mutation of /sd needs FS_WRITE");
    check_case(W, DUNEOS_FS_OP_MKDIR, "/sd", 0, 0, "mutation of /sd with FS_WRITE");

    check_case(0, DUNEOS_FS_OP_UNLINK, "/dev/null", 0, -EACCES, "unlink /dev");
    check_case(W, DUNEOS_FS_OP_UNLINK, "/dev/null", 0, 0, "unlink /dev, FS_WRITE");
}

/* ----- /sys and /proc: ADR 084 -------------------------------------------- */

#define BAT DUNEOS_PERM_BATTERY
#define FBB DUNEOS_PERM_FB
#define NETB DUNEOS_PERM_NET

static void test_sys_and_proc(void)
{
    const char *bat = "/sys/class/power_supply/battery/capacity";
    const char *bri = "/sys/class/backlight/backlight0/brightness";

    /* Reading is FS_READ and nothing else, as Linux's 0444 attributes. */
    check_case(R, DUNEOS_FS_OP_OPEN, bat, O_RDONLY, 0, "battery read, FS_READ");
    check_case(0, DUNEOS_FS_OP_OPEN, bat, O_RDONLY, -EACCES, "battery read, no bit");
    check_case(BAT, DUNEOS_FS_OP_OPEN, bat, O_RDONLY, -EACCES, "battery read, BATTERY alone");
    check_case(R, DUNEOS_FS_OP_OPEN, bri, O_RDONLY, 0, "backlight read, FS_READ");
    check_case(FBB, DUNEOS_FS_OP_OPEN, bri, O_RDONLY, -EACCES, "backlight read, FB alone");

    /* Changing an attribute needs the node's device bit (and FS_WRITE), whatever the
     * spelling of write intent. */
    static const int writes[] = { O_WRONLY, O_RDWR, O_WRONLY | O_CREAT | O_TRUNC,
                                  O_RDONLY | O_APPEND };
    for (size_t i = 0; i < sizeof(writes) / sizeof(writes[0]); i++) {
        check_case(FBB, DUNEOS_FS_OP_OPEN, bri, writes[i], -EACCES, "backlight write, FB only");
        check_case(R | W, DUNEOS_FS_OP_OPEN, bri, writes[i], -EACCES, "backlight write, no FB");
        check_case(FBB | R | W, DUNEOS_FS_OP_OPEN, bri, writes[i], 0, "backlight write");
        check_case(BAT | R | W, DUNEOS_FS_OP_OPEN, bat, writes[i], 0, "battery write");
        check_case(BAT, DUNEOS_FS_OP_OPEN, bat, writes[i], -EACCES, "battery write, BATTERY only");
        check_case(R | W, DUNEOS_FS_OP_OPEN, bat, writes[i], -EACCES, "battery write, no BATTERY");
    }
    /* ADR 047: O_RDWR needs both FS bits, here as everywhere. */
    check_case(FBB | W, DUNEOS_FS_OP_OPEN, bri, O_RDWR, -EACCES, "backlight O_RDWR, no FS_READ");
    check_case(FBB | W, DUNEOS_FS_OP_OPEN, bri, O_WRONLY, 0, "backlight O_WRONLY, no FS_READ");
    CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, bri, O_RDWR), FBB | R | W);
    CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, bat, O_RDONLY), R);
    CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, bri, O_WRONLY), FBB | W);

    /* The classes and the tree's directories need FS_READ. */
    check_case(R, DUNEOS_FS_OP_STAT, "/sys", 0, 0, "stat /sys");
    check_case(0, DUNEOS_FS_OP_STAT, "/sys", 0, -EACCES, "stat /sys, no FS_READ");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/sys/class", 0, 0, "opendir /sys/class");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/sys/class/", 0, 0, "opendir /sys/class/");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/sys/class/power_supply", 0, 0, "opendir power_supply");
    check_case(0, DUNEOS_FS_OP_OPENDIR, "/sys/class/power_supply", 0, -EACCES, "opendir, no bit");
    check_case(R, DUNEOS_FS_OP_STAT, "/sys/class/backlight/backlight0", 0, 0, "stat backlight0");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/sys/block", 0, 0, "opendir /sys/block");
    check_case(R, DUNEOS_FS_OP_OPEN, "/sys/module/supervisor/parameters/log_launches", O_RDONLY, 0, "read a switch");
    check_case(R, DUNEOS_FS_OP_OPEN, "/sys/block/mmcblk0/size", O_RDONLY, 0, "read a disk's size");
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/mtd", O_RDONLY, 0, "read /proc/mtd");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/sys/fs", 0, 0, "opendir /sys/fs");
    check_case(R, DUNEOS_FS_OP_OPEN, "/sys/fs/pstore/console-ramoops-0", O_RDONLY, 0, "read the previous boot's log");
    check_case(0, DUNEOS_FS_OP_OPEN, "/sys/fs/pstore/console-ramoops-0", O_RDONLY, -EACCES, "the same, no FS_READ");
    check_case(R, DUNEOS_FS_OP_OPEN, "/sys/fs/cgroup", O_RDONLY, -EACCES, "/sys/fs holds pstore only");

    /* Spellings the VFS may resolve to the same node get the same decision. */
    check_case(R, DUNEOS_FS_OP_OPEN, "/sys//./class/power_supply/battery/status", O_RDONLY, 0,
               "leading dot and double slash");
    check_case(~0u, DUNEOS_FS_OP_OPEN, "/sys/class/./power_supply/battery/status", O_RDONLY,
               -EACCES, "a dot inside the path is not resolved: refused");

    /* Fail-closed: any other /sys path is refused whatever the permissions. */
    static const char *refused[] = {
        "/sys/kernel", "/sys/class/net", "/sys/class/leds", "/sys/devices",
        "/sys/class/backlightx", "/sys/class/power_supply/../net", "/sys/..", "/sys/class/..",
    };
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); i++) {
        CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, refused[i], O_RDONLY),
                  DUNEOS_FS_PERM_UNMAPPED);
        check_case(~0u, DUNEOS_FS_OP_OPEN, refused[i], O_RDONLY, -EACCES, "unmapped /sys path");
        check_case(~0u, DUNEOS_FS_OP_STAT, refused[i], 0, -EACCES, "unmapped /sys stat");
    }
    check_case(0, DUNEOS_FS_OP_OPEN, "/sysx/file", O_RDONLY, -EACCES, "/sysx is an ordinary path");
    check_case(R, DUNEOS_FS_OP_OPEN, "/sysx/file", O_RDONLY, 0, "/sysx, FS_READ");

    /* /proc: every file needs FS_READ only, the routing table included. */
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/meminfo", O_RDONLY, 0, "meminfo");
    check_case(0, DUNEOS_FS_OP_OPEN, "/proc/meminfo", O_RDONLY, -EACCES, "meminfo, no bit");
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/mounts", O_RDONLY, 0, "mounts");
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/3/status", O_RDONLY, 0, "pid status");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/proc/3", 0, 0, "pid directory");
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/net/route", O_RDONLY, 0, "route, FS_READ only");
    check_case(NETB, DUNEOS_FS_OP_OPEN, "/proc/net/route", O_RDONLY, -EACCES, "route, NET alone");
    check_case(R, DUNEOS_FS_OP_OPEN, "/proc/meminfo", O_WRONLY, -EACCES, "meminfo write, no FS_WRITE");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/proc", 0, 0, "opendir /proc");
    check_case(R, DUNEOS_FS_OP_OPENDIR, "/proc/net", 0, 0, "opendir /proc/net");
    static const char *proc_refused[] = {
        "/proc/kcore", "/proc/net/tcp", "/proc/3/mem", "/proc/x/status", "/proc/../sys/x",
        "/proc/3/status/x",
    };
    for (size_t i = 0; i < sizeof(proc_refused) / sizeof(proc_refused[0]); i++)
        check_case(~0u, DUNEOS_FS_OP_OPEN, proc_refused[i], O_RDONLY, -EACCES,
                   "unmapped /proc path");

    /* The retired nodes have no row: every app is refused them. */
    check_case(~0u, DUNEOS_FS_OP_OPEN, "/dev/battery0", O_RDONLY, -EACCES, "battery0 retired");
    check_case(~0u, DUNEOS_FS_OP_OPEN, "/dev/backlight0", O_RDWR, -EACCES, "backlight0 retired");
}

/* ----- PERM-03: the ESP-IDF console VFS paths --------------------------- */

static void test_console_paths(void)
{
    static const char *paths[] = {
        "/dev/console", "/dev/uart/0", "/dev/uart/1", "/dev/uart",
        "/dev/secondary", "/dev/cdcacm",
        /* Spellings the VFS may resolve to the same mount. */
        "/dev//console", "/dev/./uart/0", "/dev/console/", "/dev/secondary/x",
    };
    static const int modes[] = { O_RDONLY, O_WRONLY, O_RDWR };
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        const char *p = paths[i];
        for (size_t m = 0; m < sizeof(modes) / sizeof(modes[0]); m++) {
            int f = modes[m];
            CHECK_INT(duneos_fs_perm_needed(DUNEOS_FS_OP_OPEN, p, f),
                      DUNEOS_PERM_UART);
            check_case(0, DUNEOS_FS_OP_OPEN, p, f, -EACCES, "perms 0");
            check_case(~DUNEOS_PERM_UART, DUNEOS_FS_OP_OPEN, p, f, -EACCES,
                       "all but UART");
            check_case(DUNEOS_PERM_UART, DUNEOS_FS_OP_OPEN, p, f, 0, "UART");
        }
        check_case(0, DUNEOS_FS_OP_STAT, p, 0, 0, "stat console");
    }
}

static void test_names(void)
{
    static const duneos_fs_op_t ops[] = {
        DUNEOS_FS_OP_OPEN, DUNEOS_FS_OP_UNLINK, DUNEOS_FS_OP_RENAME,
        DUNEOS_FS_OP_MKDIR, DUNEOS_FS_OP_RMDIR, DUNEOS_FS_OP_STAT,
        DUNEOS_FS_OP_OPENDIR,
    };
    for (size_t i = 0; i < sizeof(ops) / sizeof(ops[0]); i++)
        CHECK(strcmp(duneos_fs_op_name(ops[i]), "?") != 0);
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_STAT), "stat");
    CHECK_STR(duneos_fs_op_name(DUNEOS_FS_OP_OPENDIR), "opendir");

    static const struct { uint32_t bits; const char *want; } names[] = {
        { 0,                               "" },
        { DUNEOS_PERM_GPIO,                "GPIO" },
        { DUNEOS_PERM_UART,                "UART" },
        { DUNEOS_PERM_SPI,                 "SPI" },
        { DUNEOS_PERM_I2C,                 "I2C" },
        { DUNEOS_PERM_NET,                 "NET" },
        { DUNEOS_PERM_FS_READ,             "FS_READ" },
        { DUNEOS_PERM_FS_WRITE,            "FS_WRITE" },
        { DUNEOS_PERM_BATTERY,             "BATTERY" },
        { DUNEOS_PERM_INPUT,               "INPUT" },
        { DUNEOS_PERM_FB,                  "FB" },
        { DUNEOS_PERM_NET_RAW,             "NET_RAW" },
        { DUNEOS_PERM_AUDIO,               "AUDIO" },
        { DUNEOS_PERM_TIME,                "TIME" },
        { DUNEOS_PERM_POWER,               "POWER" },
        { R | W,                           "FS_READ|FS_WRITE" },
        { (1u << 20) | DUNEOS_PERM_GPIO,   "GPIO|?" },
        { (1u << 20) | (1u << 21),         "?" },
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char buf[64];
        duneos_perm_names(names[i].bits, buf, sizeof(buf));
        CHECK_STR(buf, names[i].want);
    }

    char small[6];
    duneos_perm_names(R | W, small, sizeof(small));
    CHECK_STR(small, "FS_RE");
    char one[1] = { 'x' };
    duneos_perm_names(R, one, sizeof(one));
    CHECK_STR(one, "");
    char nine[9];
    duneos_perm_names(R | W, nine, sizeof(nine));
    CHECK_STR(nine, "FS_READ|");
}

/* The `permissions:` value of a shipped manifest, -1 when it cannot be read. */
static long manifest_perms(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char  line[256];
    long  v = -1;
    while (fgets(line, sizeof(line), f))
        if (strncmp(line, "permissions:", 12) == 0) { v = strtol(line + 12, NULL, 0); break; }
    fclose(f);
    return v;
}

/* The owner's decision of 2026-12-24 (ADR 047 addendum): the local shells and sh hold every
 * bit; telnetd and an app without the FB bit do not. */
static void test_local_shell_rights(void)
{
    static const char *const sysfs = "/sys/class/backlight/backlight0/brightness";
    static const char *const local[] = {
        "../../apps/system/usb_shell/duneos.yaml", "../../apps/system/uart_shell/duneos.yaml",
        "../../apps/system/jtag_shell/duneos.yaml", "../../apps/user/g_shell/duneos.yaml",
        "../../apps/system/bin/sh/duneos.yaml",
    };
    for (size_t i = 0; i < sizeof(local) / sizeof(local[0]); i++) {
        long perms = manifest_perms(local[i]);
        CHECK(perms >= 0);
        CHECK_INT(duneos_fs_perm_check((uint32_t)perms, DUNEOS_FS_OP_OPEN, sysfs, O_WRONLY | O_TRUNC), 0);
        CHECK_INT(duneos_fs_perm_check((uint32_t)perms, DUNEOS_FS_OP_OPEN, "/dev/gpiochip0", O_RDWR), 0);
        CHECK_INT(duneos_fs_perm_check((uint32_t)perms, DUNEOS_FS_OP_OPEN, "/dev/dsp", O_WRONLY), 0);
        CHECK_INT(duneos_fs_perm_check((uint32_t)perms, DUNEOS_FS_OP_OPEN, "/dev/companion0", O_RDWR), -EACCES);
    }

    long telnet = manifest_perms("../../apps/system/telnetd/duneos.yaml");
    CHECK(telnet >= 0);
    CHECK_INT(duneos_fs_perm_check((uint32_t)telnet, DUNEOS_FS_OP_OPEN, sysfs, O_WRONLY | O_TRUNC), -EACCES);
    CHECK_INT(duneos_fs_perm_check((uint32_t)telnet, DUNEOS_FS_OP_OPEN, "/dev/gpiochip0", O_RDWR), -EACCES);
    CHECK_INT(duneos_fs_perm_check((uint32_t)telnet, DUNEOS_FS_OP_OPEN, "/tmp/x", O_WRONLY | O_CREAT), 0);

    static const char *const iio = "/sys/bus/iio/devices/iio:device0/in_voltage9_raw";
    CHECK_INT(duneos_fs_perm_check(DUNEOS_PERM_FS_READ, DUNEOS_FS_OP_OPEN, iio, O_RDONLY), 0);
    CHECK_INT(duneos_fs_perm_check(DUNEOS_PERM_FS_READ, DUNEOS_FS_OP_OPENDIR, "/sys/bus", 0), 0);
    CHECK_INT(duneos_fs_perm_check(0, DUNEOS_FS_OP_OPEN, iio, O_RDONLY), -EACCES);
    CHECK_INT(duneos_fs_perm_check(DUNEOS_PERM_FS_READ, DUNEOS_FS_OP_OPEN, "/sys/bus/usb/devices", O_RDONLY), -EACCES);

    long plain = manifest_perms("../../apps/system/bin/cat/duneos.yaml");
    CHECK(plain >= 0);
    CHECK((plain & DUNEOS_PERM_FB) == 0);
    CHECK_INT(duneos_fs_perm_check((uint32_t)plain, DUNEOS_FS_OP_OPEN, sysfs, O_WRONLY | O_TRUNC), -EACCES);
}

int main(void)
{
    test_path_ops();
    test_open_flags();
    test_dev_exemption();
    test_fs_read();
    test_dev_nodes();
    test_sys_and_proc();
    test_console_paths();
    test_names();
    test_local_shell_rights();
    return t_report("test_fs_perm");
}
