/*
 * mount, umount and mkfs.vfat: their arguments, and the sentence for each errno of /dev/sdctl,
 * compiled from the shipped apps/system/bin/mount/.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "sd_msg.h"
#include "sdfs_cli.h"
#include "tassert.h"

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
    CHECK(has(sd_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "USB host"));
    i.usb = SDCTL_USB_MSC_BUILT;
    CHECK(has(sd_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "usb.msc"));
    i.usb = SDCTL_USB_MTP_SESSION;
    CHECK(has(sd_message(SD_OP_FORMAT, EBUSY, &i, b, sizeof b), "MTP session"));
    i = blank();
    i.open_handles = 3;
    sd_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b);
    CHECK(has(b, "3") && has(b, "open"));
    i = blank();
    CHECK(has(sd_message(SD_OP_EJECT, EBUSY, &i, b, sizeof b), "another SD operation"));
    CHECK(has(sd_message(SD_OP_EJECT, EBUSY, NULL, b, sizeof b), "another SD operation"));

    CHECK(has(sd_message(SD_OP_EJECT, ENODEV, &i, b, sizeof b), "no card"));
    CHECK(has(sd_message(SD_OP_FORMAT, ENODEV, &i, b, sizeof b), "no card"));
    CHECK(has(sd_message(SD_OP_FORMAT, EACCES, &i, b, sizeof b), "permission"));
    CHECK(has(sd_message(SD_OP_REMOUNT, EALREADY, &i, b, sizeof b), "already mounted"));

    i.state = SDCTL_STATE_UNMOUNTABLE;
    CHECK(has(sd_message(SD_OP_REMOUNT, EIO, &i, b, sizeof b), "mkfs.vfat"));
    i.state = SDCTL_STATE_EJECTED;
    CHECK(!has(sd_message(SD_OP_REMOUNT, EIO, &i, b, sizeof b), "mkfs.vfat"));
    CHECK(has(sd_message(SD_OP_OPEN, ENOENT, NULL, b, sizeof b), "no SD slot"));

    const int errs[] = { ETIMEDOUT, ENOMEM, EINVAL, EFAULT, ENOTTY };
    char texts[5][256];
    for (int k = 0; k < 5; k++) {
        sd_message(SD_OP_FORMAT, errs[k], &i, texts[k], sizeof texts[k]);
        CHECK(texts[k][0] != '\0');
        for (int j = 0; j < k; j++) CHECK(strcmp(texts[j], texts[k]) != 0);
    }
    CHECK(sd_message(SD_OP_FORMAT, EPIPE, &i, b, sizeof b)[0] != '\0');

    char tiny[8];
    sd_message(SD_OP_EJECT, EBUSY, &i, tiny, sizeof tiny);
    CHECK(strlen(tiny) < sizeof tiny);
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
    sdfs_reset("/dev/mtdblock3 / littlefs rw 0 0\n/dev/mmcblk0p1 /sd vfat rw 0 0\n");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, argv), 1);
    CHECK_INT(g_nreq, 0);
    CHECK(strstr(g_err, "umount /sd") != NULL);

    sdfs_reset("/dev/mtdblock3 / littlefs rw 0 0\n/dev/mmcblk0p1 /sdx vfat rw 0 0\n");
    CHECK_INT(sdfs_mkfs_vfat(&IO, 2, argv), 0);
    CHECK_INT(g_nreq, 1);
}

static void test_mount_lists_vfat(void)
{
    char *argv[] = { (char *)"mount" };
    sdfs_reset("/dev/mtdblock3 / littlefs rw 0 0\n/dev/mmcblk0p1 /sd vfat rw 0 0\n");
    CHECK_INT(sdfs_mount(&IO, 1, argv), 0);
    CHECK(strstr(g_out, "/dev/mmcblk0p1 on /sd type vfat (rw)\n") != NULL);
    CHECK(strstr(g_out, "/dev/mtdblock3 on / type littlefs (rw)\n") != NULL);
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
    test_messages();
    test_csd_and_status_decoding();
    return t_report("test_sd_cli");
}
