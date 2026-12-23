/*
 * tests/host/test_sd_cli.c — SDTOOL-01: the `sd` bin's argument parsing, errno
 * messages and `sd info` rendering, compiled from the shipped
 * apps/system/bin/sd/sd_cli.c.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sd_cli.h"
#include "sdfs_cli.h"
#include "tassert.h"

static int parse(sd_args_t *a, int argc, ...)
{
    char *argv[8] = { (char *)"sd" };
    const char *v[7] = { 0 };
    __builtin_va_list ap;
    __builtin_va_start(ap, argc);
    for (int i = 1; i < argc; i++) v[i - 1] = __builtin_va_arg(ap, const char *);
    __builtin_va_end(ap);
    for (int i = 1; i < argc; i++) argv[i] = (char *)v[i - 1];
    return sd_cli_parse(argc, argv, a);
}

static void test_usage_errors(void)
{
    sd_args_t a;
    CHECK_INT(SD_EXIT_USAGE, 1);
    CHECK_INT(parse(&a, 1), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 2, "frobnicate"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 3, "info", "extra"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 3, "eject", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 3, "format", "--bogus"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 3, "format", "--label"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 4, "format", "--yes", "--label"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "TWELVECHARS!", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "A.B", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "AB ", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", " ", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "caf\xc3\xa9", "--yes"), SD_EXIT_USAGE);
    CHECK_INT(parse(&a, 5, "format", "--label", "A B", "--yes"), SD_EXIT_OK);
    CHECK_INT(parse(&a, 7, "format", "--label", "A", "--label", "B", "--yes"), SD_EXIT_USAGE);
    CHECK(strlen(SD_CLI_USAGE) > 0);
}

static void test_commands(void)
{
    sd_args_t a;
    CHECK_INT(parse(&a, 2, "info"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_INFO);
    CHECK_INT(parse(&a, 2, "eject"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_EJECT);
    CHECK_INT(parse(&a, 2, "remount"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_REMOUNT);
    CHECK_INT(parse(&a, 2, "check"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_CHECK);
}

static void test_format_forms(void)
{
    sd_args_t a;
    CHECK_INT(parse(&a, 2, "format"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_FORMAT_DRY);
    CHECK(!a.has_label);
    CHECK_INT(parse(&a, 4, "format", "--label", "DUNE"), SD_EXIT_USAGE);
    CHECK_INT(a.cmd, SD_CMD_FORMAT_DRY);
    CHECK_STR(a.label, "DUNE");

    CHECK_INT(parse(&a, 3, "format", "--yes"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_FORMAT);
    CHECK(!a.has_label);

    CHECK_INT(parse(&a, 5, "format", "--label", "DUNE", "--yes"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_FORMAT);
    CHECK(a.has_label);
    CHECK_STR(a.label, "DUNE");

    CHECK_INT(parse(&a, 5, "format", "--yes", "--label", "DUNE"), SD_EXIT_OK);
    CHECK_INT(a.cmd, SD_CMD_FORMAT);
    CHECK_STR(a.label, "DUNE");

    CHECK_INT(parse(&a, 5, "format", "--yes", "--label", "ELEVENCHARS"), SD_EXIT_OK);
    CHECK_STR(a.label, "ELEVENCHARS");
}

static sdctl_info_t blank(void)
{
    sdctl_info_t i;
    memset(&i, 0, sizeof i);
    return i;
}

static bool has(const char *hay, const char *needle)
{
    return strstr(hay, needle) != NULL;
}

static void test_messages(void)
{
    char b[256];
    sdctl_info_t i = blank();

    i.usb = SDCTL_USB_MSC_OWNS;
    CHECK(has(sd_cli_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "USB host"));
    i.usb = SDCTL_USB_MSC_BUILT;
    CHECK(has(sd_cli_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "usb.msc"));
    i.usb = SDCTL_USB_MTP_SESSION;
    CHECK(has(sd_cli_message(SD_OP_FORMAT, EBUSY, &i, b, sizeof b), "MTP session"));
    i = blank();
    i.open_handles = 3;
    sd_cli_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b);
    CHECK(has(b, "3") && has(b, "open"));
    i = blank();
    CHECK(has(sd_cli_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "another SD operation"));
    CHECK(has(sd_cli_message(SD_OP_EJECT, EBUSY, NULL, b, sizeof b), "another SD operation"));

    CHECK(has(sd_cli_message(SD_OP_EJECT, ENODEV, &i, b, sizeof b), "no card"));
    CHECK(has(sd_cli_message(SD_OP_FORMAT, ENODEV, &i, b, sizeof b), "no card"));
    CHECK(has(sd_cli_message(SD_OP_FORMAT, EACCES, &i, b, sizeof b), "permission"));
    CHECK(has(sd_cli_message(SD_OP_REMOUNT, EALREADY, &i, b, sizeof b), "already mounted"));

    i.state = SDCTL_STATE_UNMOUNTABLE;
    CHECK(has(sd_cli_message(SD_OP_REMOUNT, EIO, &i, b, sizeof b), "sd format"));
    i.state = SDCTL_STATE_EJECTED;
    CHECK(!has(sd_cli_message(SD_OP_REMOUNT, EIO, &i, b, sizeof b), "sd format"));
    CHECK(has(sd_cli_message(SD_OP_OPEN, ENOENT, NULL, b, sizeof b), "no SD slot"));

    const int errs[] = { ETIMEDOUT, ENOMEM, EINVAL, EFAULT, ENOTTY };
    char texts[5][256];
    for (int k = 0; k < 5; k++) {
        sd_cli_message(SD_OP_FORMAT, errs[k], &i, texts[k], sizeof texts[k]);
        CHECK(texts[k][0] != '\0');
        for (int j = 0; j < k; j++) CHECK(strcmp(texts[j], texts[k]) != 0);
    }
    CHECK(sd_cli_message(SD_OP_FORMAT, EPIPE, &i, b, sizeof b)[0] != '\0');

    char tiny[8];
    sd_cli_message(SD_OP_EJECT, EBUSY, &i, tiny, sizeof tiny);
    CHECK(strlen(tiny) < sizeof tiny);
}

static void test_info_rendering(void)
{
    char b[512];
    sdctl_info_t i = blank();

    i.state = SDCTL_STATE_UNMOUNTABLE;
    CHECK(has(sd_cli_render_info(&i, b, sizeof b), "unmountable"));
    CHECK(has(b, "unknown"));
    CHECK(has(b, "label:    none"));
    CHECK(!has(b, "cluster"));

    i.state = SDCTL_STATE_MOUNTED;
    CHECK(has(sd_cli_render_info(&i, b, sizeof b), "mounted"));
    i.state = SDCTL_STATE_EJECTED;
    CHECK(has(sd_cli_render_info(&i, b, sizeof b), "ejected"));
    i.state = SDCTL_STATE_NO_CARD;
    CHECK(has(sd_cli_render_info(&i, b, sizeof b), "no card"));

    i = blank();
    i.state = SDCTL_STATE_MOUNTED;
    i.card_bytes = 31914983424ull;
    i.fs_total = 31900000000ull;
    i.fs_free = 30000000000ull;
    i.fat_type = 32;
    i.cluster_bytes = 16384;
    memcpy(i.card_name, "SD32G", 6);
    memcpy(i.label, "DUNE", 5);
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "16384"));
    CHECK(has(b, "FAT32"));
    CHECK(has(b, "SD32G"));
    CHECK(has(b, "label:    DUNE"));
    CHECK(!has(b, "label:    none"));

    i.usb = SDCTL_USB_MSC_OWNS | SDCTL_USB_MSC_BUILT;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "MSC owns"));
    CHECK(has(b, "usb.msc"));
    i.usb = SDCTL_USB_MTP_SESSION;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "MTP session"));
    i.usb = 0;
    i.open_handles = 2;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "usb:      none"));
    CHECK(has(b, "open:     2"));

    i = blank();
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "protect:  none"));
    CHECK(has(b, "writes:   no error since mount"));
    i.health = SDCTL_HEALTH_WP_TEMP | SDCTL_HEALTH_WRITE_ERR;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "temporary write protect"));
    CHECK(has(b, "writes:   failed since mount"));
    i.health = SDCTL_HEALTH_WP_PERM;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "permanent write protect"));
    i.health = SDCTL_HEALTH_WP_GROUP;
    sd_cli_render_info(&i, b, sizeof b);
    CHECK(has(b, "write protect groups are enabled"));

    CHECK_STR(sd_cli_state_text(SDCTL_STATE_UNMOUNTABLE), "unmountable");
    CHECK_STR(sd_cli_state_text(SDCTL_STATE_MOUNTED), "mounted");
    CHECK_STR(sd_cli_state_text(SDCTL_STATE_EJECTED), "ejected");
    CHECK_STR(sd_cli_state_text(SDCTL_STATE_NO_CARD), "no card");
}

static void test_csd_and_status_decoding(void)
{
    uint8_t csd[16] = { 0 };
    CHECK_INT(sdctl_csd_wp_flags(csd), 0);
    csd[14] = 0x10;
    CHECK_INT(sdctl_csd_wp_flags(csd), SDCTL_HEALTH_WP_TEMP);
    csd[14] = 0x20;
    CHECK_INT(sdctl_csd_wp_flags(csd), SDCTL_HEALTH_WP_PERM);
    csd[14] = 0xff;
    CHECK_INT(sdctl_csd_wp_flags(csd), SDCTL_HEALTH_WP_PERM | SDCTL_HEALTH_WP_TEMP);
    memset(csd, 0, sizeof csd);
    csd[12] = 0x80;
    CHECK_INT(sdctl_csd_wp_flags(csd), SDCTL_HEALTH_WP_GROUP);
    CHECK_INT(sdctl_csd_wp_flags_native(0x80000000u), SDCTL_HEALTH_WP_GROUP);
    CHECK_INT(sdctl_csd_wp_flags_native(0x2000u), SDCTL_HEALTH_WP_PERM);
    CHECK_INT(sdctl_csd_wp_flags_native(0x1000u), SDCTL_HEALTH_WP_TEMP);
    CHECK_INT(sdctl_csd_wp_flags_native(0x00ffffffu & ~0x3000u), 0);

    char b[96];
    CHECK_STR(sdctl_r2_text(0, b, sizeof b), "none");
    CHECK_STR(sdctl_r2_text(0x2000, b, sizeof b), "write-protect-violation");
    CHECK_STR(sdctl_r2_text(0x0401, b, sizeof b), "idle,error");
    char tiny[8];
    CHECK_STR(sdctl_r2_text(0x2000, tiny, sizeof tiny), "write-p");

    /* ESP-IDF judges a write by its second CMD13: a refusal seen only on the
     * first must reach it. */
    sdctl_wstat_t w = { 0, 0 };
    uint32_t resp = 0x2000;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0);
    sdctl_wstat_wrote(&w);
    resp = 0x2000;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0x2000);
    resp = 0;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0x2000);
    CHECK_INT(resp, 0x2000);
    resp = 0;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0);
    CHECK_INT(resp, 0);

    sdctl_wstat_wrote(&w);
    resp = 0;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0);
    resp = 0;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0);
    CHECK_INT(resp, 0);

    sdctl_wstat_wrote(&w);
    sdctl_wstat_other(&w);
    resp = 0x2000;
    CHECK_INT(sdctl_wstat_status(&w, &resp), 0);
}

static void test_format_plan(void)
{
    char b[320];
    sdctl_info_t i = blank();
    sd_args_t a;
    memset(&a, 0, sizeof a);

    i.state = SDCTL_STATE_UNMOUNTABLE;
    sd_cli_render_plan(&i, &a, b, sizeof b);
    CHECK(has(b, "unknown"));
    CHECK(has(b, "All data on the card will be erased; add --yes to proceed."));

    i.state = SDCTL_STATE_MOUNTED;
    i.card_bytes = 8ull << 30;
    i.fs_total = 8000000000ull;
    i.fs_free = 1000000000ull;
    i.fat_type = 32;
    memcpy(i.label, "OLD", 4);
    memcpy(i.card_name, "SD8G", 5);
    a.has_label = true;
    memcpy(a.label, "NEW", 4);
    sd_cli_render_plan(&i, &a, b, sizeof b);
    CHECK(has(b, "SD8G"));
    CHECK(has(b, "FAT32"));
    CHECK(has(b, "OLD"));
    CHECK(has(b, "used"));
    CHECK(has(b, "NEW"));
    CHECK(has(b, "add --yes to proceed."));
}

/* ---- LINUX-04: mount / umount / mkfs.vfat over injected hooks ---- */

static unsigned long g_req[8];
static char          g_label[SDCTL_LABEL_MAX];
static int           g_nreq;
static int           g_fail_req_rc;
static const char   *g_mounts;
static char          g_out[512];
static char          g_err[256];

static void sdfs_reset(const char *mounts)
{
    g_nreq = 0;
    g_fail_req_rc = 0;
    g_label[0] = '\0';
    g_out[0] = g_err[0] = '\0';
    g_mounts = mounts;
}

static int h_sdctl(unsigned long req, void *arg)
{
    if (req == SDCTL_GET_INFO) {
        memset(arg, 0, sizeof(sdctl_info_t));
        return 0;
    }
    g_req[g_nreq++] = req;
    if (req == SDCTL_FORMAT && arg) snprintf(g_label, sizeof g_label, "%s", (const char *)arg);
    return g_fail_req_rc;
}

static ssize_t h_read_mounts(char *buf, size_t cap)
{
    size_t n = strlen(g_mounts);
    if (n > cap) n = cap;
    memcpy(buf, g_mounts, n);
    return (ssize_t)n;
}

static void h_out(const char *s) { strncat(g_out, s, sizeof g_out - strlen(g_out) - 1); strncat(g_out, "\n", sizeof g_out - strlen(g_out) - 1); }
static void h_err(const char *s) { snprintf(g_err, sizeof g_err, "%s", s); }

static const sdfs_io_t IO = { h_sdctl, h_read_mounts, h_out, h_err };

static void test_umount_issues_eject(void)
{
    char *argv[] = { (char *)"umount", (char *)"/sd" };
    sdfs_reset("");
    CHECK_INT(sdfs_umount(&IO, 2, argv), 0);
    CHECK_INT(g_nreq, 1);
    CHECK_INT(g_req[0], SDCTL_EJECT);

    char *bad[] = { (char *)"umount", (char *)"/tmp" };
    sdfs_reset("");
    CHECK_INT(sdfs_umount(&IO, 2, bad), 1);
    CHECK_INT(g_nreq, 0);

    g_fail_req_rc = -EBUSY;
    CHECK_INT(sdfs_umount(&IO, 2, argv), 1);
    CHECK(strstr(g_err, "busy") != NULL);
}

static void test_mount_remounts(void)
{
    char *argv[] = { (char *)"mount", (char *)"/sd" };
    sdfs_reset("");
    CHECK_INT(sdfs_mount(&IO, 2, argv), 0);
    CHECK_INT(g_nreq, 1);
    CHECK_INT(g_req[0], SDCTL_REMOUNT);

    char *bad[] = { (char *)"mount", (char *)"/dev/sda1" };
    sdfs_reset("");
    CHECK_INT(sdfs_mount(&IO, 2, bad), 1);
    CHECK_INT(g_nreq, 0);
}

static void test_mkfs_vfat_label(void)
{
    char *argv[] = { (char *)"mkfs.vfat", (char *)"-n", (char *)"DUNE",
                     (char *)"/dev/mmcblk0p1" };
    sdfs_reset("");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 4, argv), 0);
    CHECK_INT(g_nreq, 1);
    CHECK_INT(g_req[0], SDCTL_FORMAT);
    CHECK_STR(g_label, "DUNE");

    char *nolabel[] = { (char *)"mkfs.vfat", (char *)"/dev/mmcblk0p1" };
    sdfs_reset("");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, nolabel), 0);
    CHECK_INT(g_req[0], SDCTL_FORMAT);
    CHECK_STR(g_label, "");
}

static void test_mkfs_vfat_refuses_other_device(void)
{
    char *sda[] = { (char *)"mkfs.vfat", (char *)"/dev/sda1" };
    sdfs_reset("");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, sda), 1);
    CHECK_INT(g_nreq, 0);
    CHECK(g_err[0] != '\0');

    char *none[] = { (char *)"mkfs.vfat" };
    CHECK_INT(sdfs_mkfs_vfat(&IO, 1, none), 1);
    char *flag[] = { (char *)"mkfs.vfat", (char *)"-x", (char *)"/dev/mmcblk0p1" };
    CHECK_INT(sdfs_mkfs_vfat(&IO, 3, flag), 1);
    CHECK_INT(g_nreq, 0);
}

static void test_mkfs_vfat_refuses_a_mounted_card(void)
{
    char *argv[] = { (char *)"mkfs.vfat", (char *)"/dev/mmcblk0p1" };
    sdfs_reset("littlefs / littlefs rw 0 0\nvfat /sd vfat rw 0 0\n");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, argv), 1);
    CHECK_INT(g_nreq, 0);
    CHECK(strstr(g_err, "umount /sd") != NULL);

    sdfs_reset("littlefs / littlefs rw 0 0\nvfat /sdx vfat rw 0 0\n");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, argv), 0);
    CHECK_INT(g_nreq, 1);
}

static void test_mount_lists_vfat(void)
{
    char *argv[] = { (char *)"mount" };
    sdfs_reset("littlefs / littlefs rw 0 0\nvfat /sd vfat rw 0 0\n");
    CHECK_INT(sdfs_mount(&IO, 1, argv), 0);
    CHECK(strstr(g_out, "vfat on /sd type vfat (rw)\n") != NULL);
    CHECK(strstr(g_out, "littlefs on / type littlefs (rw)\n") != NULL);
    CHECK_INT(g_nreq, 0);

    sdfs_reset("devfs /dev devfs rw 0 0\n");
    CHECK_INT(sdfs_mount(&IO, 1, argv), 0);
    CHECK(strstr(g_out, "/sd") == NULL);
}

int main(void)
{
    test_umount_issues_eject();
    test_mount_remounts();
    test_mkfs_vfat_label();
    test_mkfs_vfat_refuses_other_device();
    test_mkfs_vfat_refuses_a_mounted_card();
    test_mount_lists_vfat();
    test_usage_errors();
    test_commands();
    test_format_forms();
    test_messages();
    test_info_rendering();
    test_csd_and_status_decoding();
    test_format_plan();
    return t_report("test_sd_cli");
}
