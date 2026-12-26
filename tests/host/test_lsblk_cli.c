/* lsblk from the shipped lsblk_cli.c over a board kept in a table. The layout is util-linux's. */
#include <string.h>

#include "lsblk_cli.h"
#include "tassert.h"

static bool g_card;
static char g_out[2048], g_err[128];

static const struct { const char *path, *text; bool card; } k_files[] = {
    { "/proc/mounts", "/dev/mtdblock3 / littlefs rw 0 0\n/dev/mtdblock4 /data littlefs rw 0 0\n"
                      "/dev/mmcblk0p1 /sd vfat rw 0 0\ntmpfs /tmp tmpfs rw 0 0\n", true },
    { "/proc/mounts", "/dev/mtdblock3 / littlefs rw 0 0\n/dev/mtdblock4 /data littlefs rw 0 0\n", false },
#define DISK(p, size, dev) { p "/size", size "\n", false }, { p "/dev", dev "\n", false }, \
                           { p "/ro", "0\n", false }, { p "/removable", "0\n", false }
    DISK("/sys/block/mtdblock0", "48", "31:0"),
    DISK("/sys/block/mtdblock1", "8", "31:1"),
    DISK("/sys/block/mtdblock2", "3072", "31:2"),
    DISK("/sys/block/mtdblock3", "2048", "31:3"),
    DISK("/sys/block/mtdblock4", "11136", "31:4"),
    DISK("/sys/block/mmcblk0", "62333952", "179:0"),
    DISK("/sys/block/mmcblk0/mmcblk0p1", "62325760", "179:1"),
    { "/sys/block/mmcblk0/device/name", "SD32G \n", false },
};

static int h_read(void *ctx, const char *path, char *buf, size_t n)
{
    (void)ctx;
    for (unsigned i = 0; i < sizeof(k_files) / sizeof(k_files[0]); i++) {
        if (strcmp(k_files[i].path, path) != 0 || (i < 2 && k_files[i].card != g_card)) continue;
        snprintf(buf, n, "%s", k_files[i].text);
        return (int)strlen(buf);
    }
    return -1;
}

static int h_entry(void *ctx, const char *dir, int idx, char *name, size_t n)
{
    static const char *const top[]  = { "mtdblock0", "mtdblock1", "mtdblock2", "mtdblock3", "mtdblock4", "mmcblk0" };
    static const char *const card[] = { "size", "dev", "ro", "removable", "device", "mmcblk0p1" };
    static const char *const mtd[]  = { "size", "dev", "ro", "removable" };
    (void)ctx;
    bool is_top  = strcmp(dir, "/sys/block") == 0;
    bool is_card = strcmp(dir, "/sys/block/mmcblk0") == 0;
    int  count   = is_top ? (g_card ? 6 : 5) : is_card ? 6 : 4;
    if (idx >= count) return 0;
    snprintf(name, n, "%s", is_top ? top[idx] : is_card ? card[idx] : mtd[idx]);
    return 1;
}

static int h_space(void *ctx, const char *dir, uint64_t *total, uint64_t *freeb)
{
    (void)ctx;
    if (strcmp(dir, "/sd") == 0) {
        *total = 31900000000ull;
        *freeb = 30000000000ull;
        return 0;
    }
    if (strcmp(dir, "/") != 0) return -1;
    *total = 1048576;
    *freeb = 262144;
    return 0;
}

static void h_card(void *ctx, unsigned *fat, char *label, size_t n)
{
    (void)ctx;
    *fat = 32;
    snprintf(label, n, "DUNE");
}

static void h_out(void *ctx, const char *t) { (void)ctx; strncat(g_out, t, sizeof(g_out) - strlen(g_out) - 1); }
static void h_err(void *ctx, const char *m) { (void)ctx; snprintf(g_err, sizeof(g_err), "%s", m); }

static int run(const char *words)
{
    static const lsblk_env_t env = { h_read, h_entry, h_space, h_card, h_out, h_err, NULL };
    char  buf[96], *argv[8];
    int   argc = 0;
    snprintf(buf, sizeof(buf), "%s", words);
    for (char *w = strtok(buf, " "); w; w = strtok(NULL, " ")) argv[argc++] = w;
    g_out[0] = g_err[0] = '\0';
    return lsblk_run(&env, argc, argv);
}

int main(void)
{
    g_card = true;
    CHECK_INT(run("lsblk"), 0);
    CHECK_STR(g_out,
        "NAME        MAJ:MIN RM   SIZE RO TYPE MOUNTPOINTS\n"
        "mtdblock0    31:0    0    24K  0 disk \n"
        "mtdblock1    31:1    0     4K  0 disk \n"
        "mtdblock2    31:2    0   1.5M  0 disk \n"
        "mtdblock3    31:3    0     1M  0 disk /\n"
        "mtdblock4    31:4    0   5.4M  0 disk /data\n"
        "mmcblk0     179:0    0  29.7G  0 disk \n"
        "`-mmcblk0p1 179:1    0  29.7G  0 part /sd\n");

    CHECK_INT(run("lsblk -f mmcblk0"), 0);
    CHECK_STR(g_out,
        "NAME        FSTYPE FSVER LABEL FSAVAIL FSUSE% MOUNTPOINTS\n"
        "mmcblk0                                       \n"
        "`-mmcblk0p1 vfat   FAT32 DUNE    27.9G     6% /sd\n");
    CHECK_INT(run("lsblk -f /dev/mtdblock3"), 0);
    CHECK_STR(g_out, "NAME      FSTYPE   FSVER LABEL FSAVAIL FSUSE% MOUNTPOINTS\n"
                     "mtdblock3 littlefs                256K    75% /\n");
    CHECK_INT(run("lsblk -o name,model,size /dev/mmcblk0"), 0);
    CHECK_STR(g_out, "NAME        MODEL   SIZE\nmmcblk0     SD32G  29.7G\n`-mmcblk0p1        29.7G\n");
    CHECK_INT(run("lsblk -bno SIZE,NAME mmcblk0"), 0);
    CHECK_STR(g_out, "31914983424 mmcblk0\n31910789120 `-mmcblk0p1\n");
    CHECK_INT(run("lsblk -n -oNAME mtdblock1"), 0);
    CHECK_STR(g_out, "mtdblock1\n");

    g_card = false;
    CHECK_INT(run("lsblk -no NAME"), 0);
    CHECK_STR(g_out, "mtdblock0\nmtdblock1\nmtdblock2\nmtdblock3\nmtdblock4\n");
    CHECK_INT(run("lsblk /dev/mmcblk0"), LSBLK_EXIT_NODEV);
    CHECK_STR(g_err, "/dev/mmcblk0: not a block device");
    CHECK_STR(g_out, "");

    CHECK_INT(run("lsblk -o FOO"), 1);
    CHECK_STR(g_err, "unknown column: FOO");
    CHECK_INT(run("lsblk -o"), 1);
    CHECK_INT(run("lsblk -J"), 1);
    CHECK_STR(g_err, "-J is not supported");
    CHECK_INT(run("lsblk --json"), 1);
    CHECK_STR(g_err, "--json is not supported");
    CHECK_INT(run("lsblk a b"), 1);
    CHECK_STR(g_err, LSBLK_USAGE);
    return t_report("test_lsblk_cli");
}
