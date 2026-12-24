/*
 * FIT-01: the wpa_supplicant daemon's start and its reply buffer, from the shipped
 * wpa_supplicant.c. The file is #included with the calls that leave the program (files, the
 * kernel, the heap) redirected to the stand-ins below, so app_main runs up to the point a
 * test cares about and the stand-in for duneos_exit or duneos_recv leaves it.
 */
#define _GNU_SOURCE
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/ambient.h"
#include "duneos/bin_args.h"
#include "duneos/dlog.h"
#include "duneos/eth_ioctl.h"
#include "duneos/libdune.h"
#include "duneos/logfmt.h"
#include "duneos/wifi.h"
#include "duneos/wpa_client.h"
#include "tassert.h"
#include "wifi_policy.h"
#include "wpa_ctrl.h"

#include <fcntl.h>
#include <sys/ioctl.h>
#include <net/if.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* ----- what the daemon touches, recorded -------------------------------------------- */

#define MAX_OPENS 32
static char   g_opened[MAX_OPENS][96];
static int    g_nopened;
static char   g_err[512];
static char   g_kmsg[256];
static int    g_exit_code = -1;
static jmp_buf g_leave;
static int    g_malloc_fail;
static struct { char name[64]; int active; } g_rows[8];
static int    g_nrows;
static char  *g_args[8];
static int    g_nargs;

static void   *g_reply_blk;
static size_t  g_reply_len;
static unsigned char g_reply_seen[2048];
static size_t  g_reply_seen_len;
static int     g_reply_zero_at_free = -1;

static int fake_open(const char *path, int flags, ...)
{
    (void)flags;
    if (g_nopened < MAX_OPENS) snprintf(g_opened[g_nopened], sizeof(g_opened[0]), "%s", path);
    g_nopened++;
    if (strcmp(path, WPA_REPLY_PATH) == 0) return 40;
    if (strcmp(path, "/dev/kmsg") == 0) return 41;
    return -1;
}

static int fake_mkdir(const char *path, mode_t mode) { (void)path; (void)mode; g_nopened++; return 0; }
static int fake_unlink(const char *path) { (void)path; return 0; }
static int fake_close(int fd) { (void)fd; return 0; }

static ssize_t fake_write(int fd, const void *buf, size_t n)
{
    if (fd == 41) snprintf(g_kmsg, sizeof(g_kmsg), "%.*s", (int)n, (const char *)buf);
    if (fd == 40 && n <= sizeof(g_reply_seen)) {
        memcpy(g_reply_seen, buf, n);
        g_reply_seen_len = n;
    }
    return (ssize_t)n;
}

static ssize_t fake_read(int fd, void *buf, size_t n) { (void)fd; (void)buf; (void)n; return -1; }

static void *fake_malloc(size_t n)
{
    if (g_malloc_fail) return NULL;
    void *p = malloc(n);
    if (n == 1 + WPA_REPLY_MAX + 1) { g_reply_blk = p; g_reply_len = n; }
    return p;
}

static void fake_free(void *p)
{
    if (p && p == g_reply_blk) {
        const unsigned char *b = p;
        g_reply_zero_at_free = 1;
        for (size_t i = 0; i < g_reply_len; i++)
            if (b[i]) { g_reply_zero_at_free = 0; break; }
        g_reply_blk = NULL;
    }
    free(p);
}

static void fake_exit(int code)
{
    g_exit_code = code;
    longjmp(g_leave, 1);
}

static void fake_bin_err(const char *cmd, const char *msg)
{
    snprintf(g_err + strlen(g_err), sizeof(g_err) - strlen(g_err), "%s: %s\r\n", cmd, msg);
}

static int fake_args(char *buf, size_t cap, char **argv, int max)
{
    (void)buf; (void)cap;
    for (int i = 0; i < g_nargs && i < max; i++) argv[i] = g_args[i];
    return g_nargs;
}

static void fake_dlog(dlog_level_t level, const char *fmt, ...)
{
    char b[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    snprintf(g_kmsg, sizeof(g_kmsg), "<%d>%s", level == DLOG_ERR ? 3 : 4, b);
}

#define open               fake_open
#define mkdir              fake_mkdir
#define unlink             fake_unlink
#define close              fake_close
#define write              fake_write
#define read               fake_read
#define malloc             fake_malloc
#define free               fake_free
#define duneos_exit        fake_exit
#define duneos_bin_err     fake_bin_err
#define duneos_bin_args_flags fake_args
#define dlog               fake_dlog
#define app_main           wpa_app_main

#include "wpa_supplicant.c"

#undef open
#undef mkdir
#undef unlink
#undef close
#undef write
#undef read
#undef malloc
#undef free

/* ----- the kernel the daemon asks ----------------------------------------------------- */

int duneos_supervisor_running_count(void) { return g_nrows; }

int duneos_supervisor_list_slots(duneos_slot_info_t *out, int count)
{
    int n = g_nrows < count ? g_nrows : count;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        snprintf(out[i].name, sizeof(out[i].name), "%s", g_rows[i].name);
        out[i].active = g_rows[i].active != 0;
    }
    return n;
}

bool duneos_app_running(const char *name) { (void)name; return false; }

int duneos_recv(duneos_msg_t *msg, uint32_t timeout_ms)
{
    (void)msg; (void)timeout_ms;
    g_exit_code = 99;
    longjmp(g_leave, 1);
}

void duneos_service_ready(void) {}
int  duneos_wifi_sta_connect(const char *s, const char *p, uint32_t t) { (void)s; (void)p; (void)t; return -1; }
int  duneos_wifi_sta_disconnect(void) { return 0; }
int  duneos_wifi_get_info(duneos_net_info_t *i) { (void)i; return -1; }
int  duneos_wifi_scan(duneos_wifi_ap_t *a, int n) { (void)a; (void)n; return -1; }
int  duneos_wifi_survey(duneos_wifi_bss_t *r, int max, int passive) { (void)r; (void)max; (void)passive; return -1; }

/* ----- tests ----------------------------------------------------------------------------- */

static void reset(void)
{
    g_nopened = 0;
    g_err[0] = '\0';
    g_kmsg[0] = '\0';
    g_exit_code = -1;
    g_malloc_fail = 0;
    g_nrows = 0;
    g_nargs = 0;
    g_reply_blk = NULL;
    g_reply_zero_at_free = -1;
    g_reply_seen_len = 0;
    memset(&D, 0, sizeof(D));
    D.cur_id = -1;
}

static void row(const char *name, int active)
{
    snprintf(g_rows[g_nrows].name, sizeof(g_rows[0].name), "%s", name);
    g_rows[g_nrows].active = active;
    g_nrows++;
}

static void start(int argc, char **argv)
{
    for (int i = 0; i < argc; i++) g_args[i] = argv[i];
    g_nargs = argc;
    if (setjmp(g_leave) == 0) wpa_app_main();
}

static void test_dash_b_is_refused_by_name(void)
{
    static const char *const msg = "wpa_supplicant: -B is not supported, use 'wpa_supplicant &'\r\n";
    char *alone[] = { "wpa_supplicant", "-B" };
    char *with[]  = { "wpa_supplicant", "-B", "-i", "wlan0", "-c", "/data/x.conf" };
    char *after[] = { "wpa_supplicant", "-i", "wlan0", "-B" };

    reset();
    row("wpa_supplicant", 1);
    start(2, alone);
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, msg);
    CHECK_INT(g_nopened, 0);

    reset();
    start(6, with);
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, msg);
    CHECK_INT(g_nopened, 0);

    reset();
    start(4, after);
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, msg);
    CHECK_INT(g_nopened, 0);
}

static void test_the_usage_line_has_no_dash_b(void)
{
    char *bad[] = { "wpa_supplicant", "-x" };
    reset();
    start(2, bad);
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, "wpa_supplicant: usage: wpa_supplicant [-i wlan0] [-c FILE]\r\n");
    CHECK_INT(g_nopened, 0);
}

static void test_a_second_instance_refuses_before_its_first_write(void)
{
    char *plain[] = { "wpa_supplicant" };
    reset();
    row("wpa_supplicant", 1);
    row("wpa_supplicant", 1);
    start(1, plain);
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, "wpa_supplicant: already running\r\n");
    CHECK(strstr(g_kmsg, "already running") != NULL);
    CHECK_INT(g_nopened, 0);

    reset();
    row("ntpd", 1);
    row("wpa_supplicant", 1);
    row("wpa_supplicant", 1);
    row("telnetd", 1);
    start(1, plain);
    CHECK_INT(g_exit_code, 1);
    CHECK_INT(g_nopened, 0);
}

static void test_no_memory_to_look_refuses_to_start(void)
{
    char *plain[] = { "wpa_supplicant" };
    reset();
    g_malloc_fail = 1;
    start(1, plain);
    g_malloc_fail = 0;
    CHECK_INT(g_exit_code, 1);
    CHECK_STR(g_err, "wpa_supplicant: out of memory\r\n");
    CHECK_INT(g_nopened, 0);
}

static void test_it_starts_alone_or_beside_a_stopped_record(void)
{
    char *plain[] = { "wpa_supplicant" };
    reset();
    row("wpa_supplicant", 1);
    start(1, plain);
    CHECK_INT(g_exit_code, 99);
    CHECK_STR(g_err, "");
    CHECK(g_nopened > 0);

    reset();
    start(1, plain);
    CHECK_INT(g_exit_code, 99);

    reset();
    row("wpa_supplicant", 0);
    row("wpa_supplicant", 1);
    start(1, plain);
    CHECK_INT(g_exit_code, 99);
    CHECK_STR(g_err, "");
}

static void test_a_request_with_no_memory_answers_fail(void)
{
    reset();
    D.reply_seq = 7;
    g_malloc_fail = 1;
    answer("PING");
    g_malloc_fail = 0;
    CHECK_INT(g_reply_seen_len, 5);
    CHECK_INT(g_reply_seen[0], 8);
    CHECK(memcmp(g_reply_seen + 1, "FAIL", 4) == 0);
    CHECK_INT(D.reply_seq, 8);
}

static void test_the_reply_buffer_is_wiped_before_it_is_freed(void)
{
    reset();
    answer("PING");
    CHECK(g_reply_seen_len > 1);
    CHECK(g_reply_seen[1] != 0);
    CHECK_INT(g_reply_zero_at_free, 1);
    CHECK(g_reply_blk == NULL);
}

int main(void)
{
    test_dash_b_is_refused_by_name();
    test_the_usage_line_has_no_dash_b();
    test_a_second_instance_refuses_before_its_first_write();
    test_no_memory_to_look_refuses_to_start();
    test_it_starts_alone_or_beside_a_stopped_record();
    test_a_request_with_no_memory_answers_fail();
    test_the_reply_buffer_is_wiped_before_it_is_freed();
    return t_report("test_wpa_daemon");
}
