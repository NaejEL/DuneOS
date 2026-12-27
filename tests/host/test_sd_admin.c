/*
 * tests/host/test_sd_admin.c — SETTINGS-05: the /dev/sdctl decision, the /sd
 * handle ledger and the boot-sector label reader, compiled from the shipped
 * kernel/duneos_kernel/src/sd_admin.c.
 */

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "duneos/sd_admin.h"
#include "duneos/sd_ioctl.h"
#include "tassert.h"

_Static_assert(sizeof(sdctl_info_t) == 56, "sdctl_info_t is part of the app contract");
_Static_assert(offsetof(sdctl_info_t, open_handles) == 24, "open_handles offset");
_Static_assert(offsetof(sdctl_info_t, label) == 32, "label offset");
_Static_assert(offsetof(sdctl_info_t, cluster_bytes) == 52, "cluster_bytes replaces reserved1");
_Static_assert(SDCTL_STATE_NO_CARD == 0 && SDCTL_STATE_MOUNTED == 1 &&
               SDCTL_STATE_EJECTED == 2 && SDCTL_STATE_UNMOUNTABLE == 3,
               "the appended state keeps the old values");

static sd_admin_state_t ok_state(void)
{
    sd_admin_state_t st = { .permitted = true, .mounted = true };
    return st;
}

static void test_decision_table(void)
{
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), 0);
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), 0);
    st.mounted = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_REMOUNT, &st), 0);

    st = ok_state();
    st.permitted = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -EACCES);

    st = ok_state();
    st.mounted = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -ENODEV);
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), 0);

    st.permitted = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EACCES);
    st = ok_state();
    st.mounted = false;
    st.mtp_session = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EBUSY);
    st = ok_state();
    st.mounted = false;
    st.msc_registered = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EBUSY);
    st = ok_state();
    st.mounted = false;
    st.msc_host_owns = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EBUSY);
    st = ok_state();
    st.mounted = false;
    st.op_in_progress = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EBUSY);

    st = ok_state();
    CHECK_INT(sd_admin_decide(SD_ADMIN_REMOUNT, &st), -EALREADY);

    st = ok_state();
    st.msc_registered = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -EBUSY);
    st = ok_state();
    st.msc_host_owns = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &st), -EBUSY);
    st = ok_state();
    st.mounted = false;
    st.msc_registered = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_REMOUNT, &st), -EBUSY);

    st = ok_state();
    st.mtp_session = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -EBUSY);

    st = ok_state();
    st.open_count = 1;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -EBUSY);

    st = ok_state();
    st.op_in_progress = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &st), -EBUSY);

    CHECK_INT(sd_admin_decide((sd_admin_op_t)99, &st), -EINVAL);
}

static void test_decision_precedence(void)
{
    sd_admin_state_t all = { .permitted = false, .mounted = false,
                             .msc_registered = true, .msc_host_owns = true,
                             .mtp_session = true, .open_count = 3,
                             .op_in_progress = true };
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -EACCES);
    all.permitted = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -ENODEV);
    CHECK_INT(sd_admin_decide(SD_ADMIN_FORMAT, &all), -EBUSY);
    CHECK_INT(sd_admin_decide(SD_ADMIN_REMOUNT, &all), -EBUSY);
    all.mounted = true;
    CHECK_INT(sd_admin_decide(SD_ADMIN_REMOUNT, &all), -EALREADY);
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -EBUSY);
    all.msc_registered = false;
    all.msc_host_owns = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -EBUSY);
    all.mtp_session = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -EBUSY);
    all.open_count = 0;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), -EBUSY);
    all.op_in_progress = false;
    CHECK_INT(sd_admin_decide(SD_ADMIN_EJECT, &all), 0);
}

static bool g_fd_open[128];
static int g_probe_closed_errno = EBADF;
static int fake_fd_probe(int fd) { return g_fd_open[fd] ? 0 : g_probe_closed_errno; }

static bool g_mtp;
static bool fake_mtp(void) { return g_mtp; }

static int g_lock_depth, g_lock_calls;
static void fake_lock(void)   { g_lock_depth++; g_lock_calls++; }
static void fake_unlock(void) { g_lock_depth--; }

static void fresh(void)
{
    sd_admin_reset();
    memset(g_fd_open, 0, sizeof g_fd_open);
    g_mtp = false;
    sd_admin_set_fd_probe(NULL);
    sd_admin_set_mtp_probe(NULL);
}

static int open_fd(const char *path, int fd)
{
    int held = sd_admin_hold(path);
    if (held < 0) return held;
    g_fd_open[fd] = true;
    return sd_admin_fd_bind(held, fd);
}

static void close_fd(int fd)
{
    int counted = sd_admin_fd_unbind(fd);
    g_fd_open[fd] = false;
    sd_admin_release(counted);
}

static void test_path_match(void)
{
    CHECK(sd_admin_path_on_sd("/sd"));
    CHECK(sd_admin_path_on_sd("/sd/"));
    CHECK(sd_admin_path_on_sd("/sd/x"));
    CHECK(sd_admin_path_on_sd("/sd/apps/a.dap"));
    CHECK(!sd_admin_path_on_sd("/sdx"));
    CHECK(!sd_admin_path_on_sd("/sdx/y"));
    CHECK(!sd_admin_path_on_sd("/data"));
    CHECK(!sd_admin_path_on_sd("/bin/sd"));
    CHECK(!sd_admin_path_on_sd("sd/x"));
    CHECK(!sd_admin_path_on_sd(""));
    CHECK(!sd_admin_path_on_sd(NULL));
}

static void test_ledger_counts_sd_paths_only(void)
{
    fresh();
    CHECK_INT(open_fd("/sd", 5), 0);
    CHECK_INT(sd_admin_open_count(), 1);
    CHECK_INT(open_fd("/sd/x", 6), 0);
    CHECK_INT(sd_admin_open_count(), 2);
    CHECK_INT(open_fd("/sdx", 7), 0);
    CHECK_INT(open_fd("/data/y", 8), 0);
    CHECK_INT(open_fd("/bin/z", 9), 0);
    CHECK_INT(sd_admin_open_count(), 2);

    close_fd(7);
    close_fd(8);
    CHECK_INT(sd_admin_open_count(), 2);
    close_fd(5);
    CHECK_INT(sd_admin_open_count(), 1);
    close_fd(6);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_close_never_underflows(void)
{
    fresh();
    CHECK_INT(open_fd("/sd/a", 4), 0);
    close_fd(4);
    CHECK_INT(sd_admin_open_count(), 0);
    close_fd(4);
    close_fd(4);
    sd_admin_release(0);
    sd_admin_release(1);
    CHECK_INT(sd_admin_open_count(), 0);
    CHECK_INT(sd_admin_fd_unbind(-1), 0);
    CHECK_INT(sd_admin_fd_unbind(500), 0);
    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(sd_admin_open_count(), 1);
}

static void test_failed_open_releases_its_slot(void)
{
    fresh();
    int held = sd_admin_hold("/sd/missing");
    CHECK_INT(held, 1);
    CHECK_INT(sd_admin_open_count(), 1);
    CHECK_INT(sd_admin_fd_bind(held, -1), 0);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_fd_out_of_range_is_refused(void)
{
    fresh();
    int held = sd_admin_hold("/sd/a");
    CHECK_INT(sd_admin_fd_bind(held, 400), -EMFILE);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_dup_counts(void)
{
    fresh();
    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(sd_admin_fd_dup(4, 10), 0);
    CHECK_INT(sd_admin_open_count(), 2);
    CHECK_INT(sd_admin_fd_dup(4, 10), 0);
    CHECK_INT(sd_admin_open_count(), 2);
    close_fd(4);
    CHECK_INT(sd_admin_open_count(), 1);
    close_fd(10);
    CHECK_INT(sd_admin_open_count(), 0);

    CHECK_INT(sd_admin_fd_dup(3, 11), 0);
    CHECK_INT(sd_admin_open_count(), 0);

    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(sd_admin_fd_dup(4, 400), -EMFILE);
}

static void test_dup_over_a_counted_fd_with_an_uncounted_one_drops_it(void)
{
    fresh();
    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(open_fd("/data/b", 5), 0);
    CHECK_INT(sd_admin_fd_dup(5, 4), 0);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_directory_handles(void)
{
    fresh();
    int a, b, c;
    int held = sd_admin_hold("/sd/apps");
    CHECK_INT(sd_admin_dir_bind(held, &a), 0);
    CHECK_INT(sd_admin_open_count(), 1);
    held = sd_admin_hold("/sd/bin");
    CHECK_INT(sd_admin_dir_bind(held, &b), 0);
    CHECK_INT(sd_admin_open_count(), 2);
    held = sd_admin_hold("/data");
    CHECK_INT(held, 0);
    CHECK_INT(sd_admin_dir_bind(held, &c), 0);
    CHECK_INT(sd_admin_open_count(), 2);

    int counted = sd_admin_dir_unbind(&a);
    CHECK_INT(counted, 1);
    CHECK_INT(sd_admin_open_count(), 2);
    sd_admin_release(counted);
    CHECK_INT(sd_admin_open_count(), 1);
    CHECK_INT(sd_admin_dir_unbind(&a), 0);
    CHECK_INT(sd_admin_dir_unbind(&c), 0);
    CHECK_INT(sd_admin_dir_unbind(NULL), 0);
    sd_admin_release(sd_admin_dir_unbind(&b));
    CHECK_INT(sd_admin_open_count(), 0);

    held = sd_admin_hold("/sd/x");
    CHECK_INT(sd_admin_dir_bind(held, NULL), 0);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_directories_past_the_table_still_open_and_block_eject(void)
{
    fresh();
    enum { N = 100 };
    static int objs[N];
    for (int i = 0; i < N; i++)
        CHECK_INT(sd_admin_dir_bind(sd_admin_hold("/sd/d"), &objs[i]), 0);
    CHECK_INT(sd_admin_open_count(), (uint32_t)N);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    for (int i = 0; i < N; i++)
        sd_admin_release(sd_admin_dir_unbind(&objs[i]));
    CHECK_INT(sd_admin_open_count(), 0);
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_nested_directories_deeper_than_eight(void)
{
    fresh();
    static int objs[24];
    for (int i = 0; i < 24; i++)
        CHECK_INT(sd_admin_dir_bind(sd_admin_hold("/sd/d"), &objs[i]), 0);
    CHECK_INT(sd_admin_open_count(), 24);
    for (int i = 23; i >= 0; i--)
        sd_admin_release(sd_admin_dir_unbind(&objs[i]));
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_a_probe_failing_with_einval_keeps_the_fd_counted(void)
{
    fresh();
    sd_admin_set_fd_probe(fake_fd_probe);
    CHECK_INT(open_fd("/sd/a", 4), 0);
    g_fd_open[4] = false;
    g_probe_closed_errno = EINVAL;
    CHECK_INT(sd_admin_open_count(), 1);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    g_probe_closed_errno = EBADF;
    CHECK_INT(sd_admin_open_count(), 0);
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_a_close_in_flight_keeps_the_count_raised(void)
{
    fresh();
    CHECK_INT(open_fd("/sd/a", 4), 0);
    int counted = sd_admin_fd_unbind(4);
    CHECK_INT(counted, 1);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    CHECK_INT(st.open_count, 1);
    sd_admin_release(counted);
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_open_begun_before_the_check_is_counted(void)
{
    fresh();
    int held = sd_admin_hold("/sd/slow");
    CHECK_INT(held, 1);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    CHECK_INT(st.open_count, 1);
    CHECK_INT(sd_admin_busy(), false);
    CHECK_INT(sd_admin_fd_bind(held, -1), 0);
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_open_during_an_operation_is_refused(void)
{
    fresh();
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_FORMAT, &st), 0);
    CHECK(sd_admin_busy());
    CHECK_INT(sd_admin_hold("/sd/x"), -EBUSY);
    CHECK_INT(sd_admin_hold("/sd"), -EBUSY);
    CHECK_INT(sd_admin_hold("/data/x"), 0);
    CHECK_INT(sd_admin_open_count(), 0);

    sd_admin_state_t other = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &other), -EBUSY);
    CHECK(other.op_in_progress);

    sd_admin_end();
    CHECK(!sd_admin_busy());
    CHECK_INT(sd_admin_hold("/sd/x"), 1);
    sd_admin_release(1);
}

static void test_a_refused_check_does_not_raise_the_flag(void)
{
    fresh();
    sd_admin_state_t st = ok_state();
    st.permitted = false;
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EACCES);
    CHECK(!sd_admin_busy());
}

static void test_eject_with_nothing_open(void)
{
    fresh();
    sd_admin_set_mtp_probe(fake_mtp);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    CHECK_INT(st.open_count, 0);
    CHECK(!st.mtp_session);
    CHECK(!st.msc_registered && !st.msc_host_owns);
    sd_admin_end();
}

static void test_mtp_session_is_read_in_the_check(void)
{
    fresh();
    sd_admin_set_mtp_probe(fake_mtp);
    g_mtp = true;
    CHECK(sd_admin_mtp_session());
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    CHECK(st.mtp_session);
    CHECK(!sd_admin_busy());
    g_mtp = false;
    CHECK(!sd_admin_mtp_session());
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_fds_the_supervisor_closed_are_reclaimed(void)
{
    fresh();
    sd_admin_set_fd_probe(fake_fd_probe);
    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(open_fd("/sd/b", 5), 0);
    g_fd_open[4] = false;
    CHECK_INT(sd_admin_open_count(), 1);
    g_fd_open[5] = false;
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
}

static void test_a_reused_fd_number_is_not_counted_twice(void)
{
    fresh();
    CHECK_INT(open_fd("/sd/a", 4), 0);
    CHECK_INT(open_fd("/sd/b", 4), 0);
    CHECK_INT(sd_admin_open_count(), 1);
    CHECK_INT(open_fd("/data/c", 4), 0);
    CHECK_INT(sd_admin_open_count(), 0);
}

static void test_the_lock_brackets_every_mutation(void)
{
    fresh();
    sd_admin_set_lock(fake_lock, fake_unlock);
    g_lock_calls = 0;
    CHECK_INT(open_fd("/sd/a", 4), 0);
    sd_admin_state_t st = ok_state();
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), -EBUSY);
    close_fd(4);
    CHECK_INT(sd_admin_begin(SD_ADMIN_EJECT, &st), 0);
    sd_admin_end();
    CHECK(sd_admin_busy() == false);
    CHECK(g_lock_calls >= 8);
    CHECK_INT(g_lock_depth, 0);
    sd_admin_set_lock(NULL, NULL);
}

static void put_le16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

static void make_fat32(uint8_t *s, const char *label)
{
    memset(s, 0, 512);
    s[0] = 0xEB; s[1] = 0x58; s[2] = 0x90;
    put_le16(s + 11, 512);
    s[13] = 32;
    s[16] = 2;
    put_le16(s + 22, 0);
    s[66] = 0x29;
    memset(s + 71, ' ', 11);
    memcpy(s + 71, label, strlen(label));
    s[510] = 0x55; s[511] = 0xAA;
}

static void make_fat16(uint8_t *s, const char *label)
{
    memset(s, 0, 512);
    s[0] = 0xEB; s[1] = 0x3C; s[2] = 0x90;
    put_le16(s + 11, 512);
    s[13] = 4;
    s[16] = 2;
    put_le16(s + 22, 64);
    s[38] = 0x29;
    memset(s + 43, ' ', 11);
    memcpy(s + 43, label, strlen(label));
    s[510] = 0x55; s[511] = 0xAA;
}

static void test_boot_label_fat32_and_fat16(void)
{
    uint8_t s[512];
    char out[12];

    make_fat32(s, "MYCARD");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "MYCARD");

    make_fat32(s, "ELEVENCHARS");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "ELEVENCHARS");

    make_fat32(s, "A B");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "A B");

    make_fat16(s, "OLDCARD");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "OLDCARD");
}

static void test_boot_label_none_and_garbage(void)
{
    uint8_t s[512];
    char out[12];

    make_fat32(s, "NO NAME");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "");

    make_fat32(s, "");
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "");

    make_fat32(s, "X");
    s[66] = 0x28;
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "");

    make_fat32(s, "X");
    s[71] = 0x01;
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "?");

    make_fat32(s, "X");
    s[511] = 0;
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);
    CHECK_STR(out, "");

    memset(s, 0, sizeof s);
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);

    make_fat32(s, "X");
    put_le16(s + 11, 513);
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);
    make_fat32(s, "X");
    s[13] = 3;
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);
    make_fat32(s, "X");
    s[16] = 0;
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);
}

static void test_mbr_first_partition(void)
{
    uint8_t s[512];
    memset(s, 0, sizeof s);
    s[446 + 4] = 0x0C;
    s[446 + 8] = 0x00; s[446 + 9] = 0x20; s[446 + 10] = 0x00; s[446 + 11] = 0x00;
    s[510] = 0x55; s[511] = 0xAA;
    CHECK_INT(sd_admin_mbr_first_lba(s), 0x2000);
    s[446 + 12] = 0x00; s[446 + 13] = 0x00; s[446 + 14] = 0xB7; s[446 + 15] = 0x03;
    CHECK_INT(sd_admin_mbr_first_sectors(s), 0x03B70000);

    s[446 + 4] = 0;
    CHECK_INT(sd_admin_mbr_first_lba(s), 0);
    CHECK_INT(sd_admin_mbr_first_sectors(s), 0);

    s[446 + 4] = 0x0C;
    s[511] = 0;
    CHECK_INT(sd_admin_mbr_first_lba(s), 0);

    make_fat32(s, "X");
    CHECK_INT(sd_admin_mbr_first_lba(s), 0);
    CHECK_INT(sd_admin_mbr_first_sectors(s), 0);     /* a card formatted with no partition table */

    char out[12];
    memset(s, 0, sizeof s);
    s[446 + 4] = 0x0C;
    s[446 + 8] = 0x80;
    s[510] = 0x55; s[511] = 0xAA;
    CHECK_INT(sd_admin_boot_label(s, out), -ENOENT);
}

static void test_label_normalize(void)
{
    char out[12];
    CHECK_INT(sd_admin_label_normalize("card", out), 0);
    CHECK_STR(out, "CARD");
    CHECK_INT(sd_admin_label_normalize("My_Card-1", out), 0);
    CHECK_STR(out, "MY_CARD-1");
    CHECK_INT(sd_admin_label_normalize("A B", out), 0);
    CHECK_STR(out, "A B");
    CHECK_INT(sd_admin_label_normalize("ELEVENCHARS", out), 0);
    CHECK_STR(out, "ELEVENCHARS");

    CHECK_INT(sd_admin_label_normalize("", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("TWELVECHARS!", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("TWELVECHARSX", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("A.B", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("A/B", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("caf\xc3\xa9", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize("A ", out), -EINVAL);
    CHECK_INT(sd_admin_label_normalize(NULL, out), -EINVAL);
}

static void test_boot_label_roundtrip(void)
{
    uint8_t s[512];
    char out[12];

    make_fat32(s, "");
    CHECK_INT(sd_admin_boot_label_set(s, "dune os"), 0);
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "DUNE OS");

    make_fat16(s, "OLD");
    CHECK_INT(sd_admin_boot_label_set(s, "ELEVENCHARS"), 0);
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "ELEVENCHARS");
    CHECK_INT(sd_admin_boot_label_set(s, "X"), 0);
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "X");

    make_fat32(s, "KEEP");
    CHECK_INT(sd_admin_boot_label_set(s, "bad!"), -EINVAL);
    CHECK_INT(sd_admin_boot_label_set(s, ""), -EINVAL);
    CHECK_INT(sd_admin_boot_label(s, out), 0);
    CHECK_STR(out, "KEEP");

    make_fat32(s, "X");
    s[66] = 0x28;
    CHECK_INT(sd_admin_boot_label_set(s, "NEW"), -ENOENT);
    make_fat32(s, "X");
    s[511] = 0;
    CHECK_INT(sd_admin_boot_label_set(s, "NEW"), -ENOENT);
}

static void test_mount_outcome_states(void)
{
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_OK, true, SDCTL_STATE_NO_CARD), SDCTL_STATE_MOUNTED);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_OK, false, SDCTL_STATE_UNMOUNTABLE), SDCTL_STATE_MOUNTED);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_BAD_FS, true, SDCTL_STATE_NO_CARD), SDCTL_STATE_UNMOUNTABLE);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_BAD_FS, false, SDCTL_STATE_EJECTED), SDCTL_STATE_UNMOUNTABLE);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_NO_CARD, true, SDCTL_STATE_NO_CARD), SDCTL_STATE_NO_CARD);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_NO_CARD, false, SDCTL_STATE_EJECTED), SDCTL_STATE_EJECTED);
    CHECK_INT(sd_admin_state_after_mount(SD_MOUNT_NO_CARD, false, SDCTL_STATE_UNMOUNTABLE), SDCTL_STATE_UNMOUNTABLE);
}

typedef struct {
    int  bring_rc, mkfs_rc, label_rc, mount_rc;
    char calls[16];
    int  n;
} fmt_fake_t;

static void note(fmt_fake_t *f, char c) { f->calls[f->n++] = c; f->calls[f->n] = '\0'; }
static int  fk_bring(void *c)  { fmt_fake_t *f = c; note(f, 'b'); return f->bring_rc; }
static int  fk_mkfs(void *c)   { fmt_fake_t *f = c; note(f, 'f'); return f->mkfs_rc; }
static int  fk_label(void *c)  { fmt_fake_t *f = c; note(f, 'l'); return f->label_rc; }
static int  fk_mount(void *c)  { fmt_fake_t *f = c; note(f, 'm'); return f->mount_rc; }
static void fk_release(void *c) { note(c, 'r'); }

static const sd_format_ops_t k_fake_ops = {
    .bring_up = fk_bring, .mkfs = fk_mkfs, .write_label = fk_label,
    .mount = fk_mount, .release = fk_release,
};

static void test_format_unmounted_sequence(void)
{
    uint8_t state = SDCTL_STATE_UNMOUNTABLE;

    fmt_fake_t f = { 0 };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), 0);
    CHECK_STR(f.calls, "bflm");
    CHECK_INT(state, SDCTL_STATE_MOUNTED);

    state = SDCTL_STATE_EJECTED;
    f = (fmt_fake_t){ .bring_rc = -ENODEV };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), -ENODEV);
    CHECK_STR(f.calls, "b");
    CHECK_INT(state, SDCTL_STATE_EJECTED);

    state = SDCTL_STATE_NO_CARD;
    f = (fmt_fake_t){ .bring_rc = -ENOMEM };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), -ENOMEM);
    CHECK_INT(state, SDCTL_STATE_NO_CARD);

    state = SDCTL_STATE_EJECTED;
    f = (fmt_fake_t){ .mkfs_rc = -EIO };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), -EIO);
    CHECK_STR(f.calls, "bfr");
    CHECK_INT(state, SDCTL_STATE_UNMOUNTABLE);

    state = SDCTL_STATE_UNMOUNTABLE;
    f = (fmt_fake_t){ .mount_rc = -EIO };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), -EIO);
    CHECK_STR(f.calls, "bflmr");
    CHECK(state != SDCTL_STATE_MOUNTED);

    state = SDCTL_STATE_EJECTED;
    f = (fmt_fake_t){ 0 };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), 0);
    CHECK_INT(state, SDCTL_STATE_MOUNTED);

    state = SDCTL_STATE_EJECTED;
    f = (fmt_fake_t){ .label_rc = -EIO };
    CHECK_INT(sd_admin_format_unmounted(&k_fake_ops, &f, &state), -EIO);
    CHECK_STR(f.calls, "bflm");
    CHECK_INT(state, SDCTL_STATE_MOUNTED);

    sd_format_ops_t no_label = k_fake_ops;
    no_label.write_label = NULL;
    f = (fmt_fake_t){ 0 };
    CHECK_INT(sd_admin_format_unmounted(&no_label, &f, &state), 0);
    CHECK_STR(f.calls, "bfm");
}

int main(void)
{
    test_decision_table();
    test_decision_precedence();
    test_path_match();
    test_ledger_counts_sd_paths_only();
    test_close_never_underflows();
    test_failed_open_releases_its_slot();
    test_fd_out_of_range_is_refused();
    test_dup_counts();
    test_dup_over_a_counted_fd_with_an_uncounted_one_drops_it();
    test_directory_handles();
    test_directories_past_the_table_still_open_and_block_eject();
    test_nested_directories_deeper_than_eight();
    test_a_close_in_flight_keeps_the_count_raised();
    test_open_begun_before_the_check_is_counted();
    test_open_during_an_operation_is_refused();
    test_a_refused_check_does_not_raise_the_flag();
    test_eject_with_nothing_open();
    test_mtp_session_is_read_in_the_check();
    test_fds_the_supervisor_closed_are_reclaimed();
    test_a_probe_failing_with_einval_keeps_the_fd_counted();
    test_a_reused_fd_number_is_not_counted_twice();
    test_the_lock_brackets_every_mutation();
    test_boot_label_fat32_and_fat16();
    test_boot_label_none_and_garbage();
    test_mbr_first_partition();
    test_label_normalize();
    test_boot_label_roundtrip();
    test_mount_outcome_states();
    test_format_unmounted_sequence();
    return t_report("test_sd_admin");
}
