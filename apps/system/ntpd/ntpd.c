/*
 * ntpd — the network time client, BusyBox ntpd's name and flags (ADR 053, ADR 083).
 *
 *   ntpd [-n] [-q] [-p SERVER]...
 *
 * Sets the wall clock over SNTP whenever any interface has a default route, WiFi or
 * Ethernet alike, and again every hour. -q sets it once and exits (0 on success, 1 when no
 * server answered within a minute). Servers: the -p operands, else the `server` lines of
 * /etc/ntp.conf (override /data/ntpd/ntp.conf), else pool.ntp.org.
 *
 * It replaces the SNTP step that lived inside the WiFi daemon, which an Ethernet board
 * never ran. ntpd_conf.c and sntp.c are the host-tested parts.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/dlog.h>
#include <duneos/libdune.h>
#include <duneos/logfmt.h>
#include <duneos/wifi.h>

#include "ntpd_conf.h"
#include "sntp.h"

/* The app toolchain's <sys/time.h> does not declare it; the kernel exports
 * it under DUNEOS_PERM_TIME and ignores tz. */
int settimeofday(const struct timeval *tv, const void *tz);
extern int usleep(unsigned int useconds);

#define QUIT_DEADLINE_S 60
#define LINK_WAIT_MS    5000
#define IDLE_S          10

static uint32_t mono_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec;
}

static void load_file_servers(ntpd_servers_t *file)
{
    file->n = 0;
    char path[48];
    if (duneos_conf_find("ntpd", "ntp.conf", "/etc/ntp.conf", path, sizeof path) != 0) return;

    static char text[256];
    int fd = open(path, O_RDONLY);
    if (fd < 0) return;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0) return;
    text[n] = '\0';

    char msg[96];
    if (ntpd_conf_parse(text, file, msg, sizeof msg) != 0) {
        DLOGE("%s", msg);
        duneos_bin_err("ntpd", msg);
        duneos_exit(2);
    }
}

static int sync_once(const ntpd_servers_t *servers, log_repeat_t *rep)
{
    int rc = -EHOSTUNREACH;
    for (int i = 0; i < servers->n && rc != 0; i++) {
        sntp_time_t t;
        rc = sntp_query(servers->host[i], SNTP_TIMEOUT_MS, &t);
        if (rc == 0) {
            struct timeval tv = { .tv_sec = (time_t)t.unix_sec, .tv_usec = (suseconds_t)t.usec };
            if (settimeofday(&tv, NULL) != 0) rc = -errno;
        }
        if (rc == 0) {
            if (log_repeat_ok(rep)) DLOGI("clock sync recovered");
            DLOGI("sntp %s: clock set to %lld", servers->host[i], (long long)t.unix_sec);
        } else if (log_repeat_failed(rep)) {
            DLOGW("sntp %s failed (errno %d)", servers->host[i], -rc);
        }
    }
    return rc;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[10];
    char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 10);
    if (argc <= 0) { argc = 1; argv[0] = (char *)"ntpd"; }

    static ntpd_args_t args;
    if (ntpd_parse_args(argc, argv, &args) != 0) {
        if (args.bad == '-') duneos_bin_err("ntpd", NTPD_USAGE);
        else duneos_bin_badopt("ntpd", (char)args.bad, NTPD_USAGE);
        duneos_exit(NTPD_EXIT_USAGE);
    }

    dlog_open("ntpd");

    static ntpd_servers_t file, servers;
    if (args.peers.n == 0) load_file_servers(&file);
    ntpd_servers_pick(&args.peers, &file, &servers);

    sntp_sched_t sched;
    sntp_sched_reset(&sched);
    log_repeat_t rep = { 0 };
    uint32_t start = mono_seconds();

    for (;;) {
        int has_route = duneos_netif_wait_ip(LINK_WAIT_MS) == 0;
        const ntpd_iface_t route[1] = { { "default", has_route } };
        uint32_t now = mono_seconds();

        if (ntpd_link_up(route, 1) && sntp_due(&sched, true, now)) {
            int rc = sync_once(&servers, &rep);
            sntp_sched_note(&sched, rc == 0, mono_seconds());
        }

        if (args.quit) {
            if (sched.synced) duneos_exit(0);
            if (now - start >= QUIT_DEADLINE_S) duneos_exit(1);
        }
        if (has_route) usleep((unsigned)IDLE_S * 1000000u);
    }
}
