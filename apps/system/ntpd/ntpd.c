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

/* wpa_supplicant respawns `ntpd -q` every NTP_RETRY_S while the clock is unreachable: the streak
 * outlives the process so those respawns together stay within LOG_REPEAT_LIMIT lines. */
#define STREAK_PATH     "/run/ntpd_streak"

#define QUIT_DEADLINE_S 60
#define LINK_WAIT_MS    5000
#define IDLE_S          10
#define NO_ROUTE_S      1

static uint32_t mono_seconds(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)ts.tv_sec;
}

/* Byte 0 counts failed syncs, byte 1 refused configurations: a bad ntp.conf must not use up the
 * budget of sync warnings, nor the reverse. */
enum { STREAK_SYNC = 0, STREAK_CONF = 1, STREAK_N = 2 };

static void streak_load(uint8_t *b)
{
    b[0] = b[1] = 0;
    int fd = open(STREAK_PATH, O_RDONLY);
    if (fd < 0) return;
    if (read(fd, b, STREAK_N) < 0) b[0] = b[1] = 0;
    close(fd);
}

/* Rewritten in place, never truncated: with WiFi up /run is below its chunk threshold and an
 * O_TRUNC rewrite would give the chunk back and take it again on every try. */
static void streak_store(const uint8_t *b)
{
    int fd = open(STREAK_PATH, O_WRONLY | O_CREAT, 0644);
    if (fd < 0) return;
    if (write(fd, b, STREAK_N) < 0) { /* the next run counts again from the file it finds */ }
    close(fd);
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
    uint8_t st[STREAK_N];
    streak_load(st);
    if (ntpd_conf_parse(text, file, msg, sizeof msg) != 0) {
        log_repeat_t rep = { st[STREAK_CONF] };
        if (log_repeat_failed(&rep)) {
            DLOGE("%s", msg);
            st[STREAK_CONF] = (uint8_t)rep.streak;
            streak_store(st);
        }
        duneos_bin_err("ntpd", msg);
        duneos_exit(2);
    }
    if (st[STREAK_CONF]) {
        st[STREAK_CONF] = 0;
        streak_store(st);
    }
}

static int sync_once(const ntpd_servers_t *servers, log_repeat_t *rep, uint8_t *st)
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
            if (log_repeat_ok(rep)) {
                st[STREAK_SYNC] = 0;
                streak_store(st);
            }
        } else if (rep->streak <= LOG_REPEAT_LIMIT) {
            if (log_repeat_failed(rep)) DLOGW("sntp %s failed (errno %d)", servers->host[i], -rc);
            st[STREAK_SYNC] = (uint8_t)rep->streak;
            streak_store(st);
        }
    }
    return rc;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[10];
    int argc = duneos_bin_args_flags(ab, sizeof(ab), argv, 10);
    if (argc < 0) { argc = 2; argv[1] = (char *)"-"; }
    if (argc == 0) argc = 1;

    static ntpd_args_t args;
    if (ntpd_parse_args(argc, argv, &args) != 0) {
        duneos_bin_err("ntpd", NTPD_USAGE);
        duneos_exit(NTPD_EXIT_USAGE);
    }

    static ntpd_servers_t file, servers;
    if (args.peers.n == 0) load_file_servers(&file);
    ntpd_servers_pick(&args.peers, &file, &servers);

    sntp_sched_t sched;
    sntp_sched_reset(&sched);
    uint8_t st[STREAK_N];
    streak_load(st);
    log_repeat_t rep = { st[STREAK_SYNC] };
    uint32_t start = mono_seconds();

    for (;;) {
        int has_route = duneos_netif_wait_ip(LINK_WAIT_MS) == 0;
        const ntpd_iface_t route[1] = { { "default", has_route } };
        uint32_t now = mono_seconds();

        if (ntpd_link_up(route, 1) && sntp_due(&sched, true, now)) {
            int rc = sync_once(&servers, &rep, st);
            sntp_sched_note(&sched, rc == 0, mono_seconds());
        }

        if (args.quit) {
            if (sched.synced) duneos_exit(0);
            if (now - start >= QUIT_DEADLINE_S) duneos_exit(1);
        }
        /* The wait above returns at once while no interface is registered (WiFi never started):
         * without a pause of our own the loop starves the idle task and the board reboots. */
        usleep((has_route ? IDLE_S : NO_ROUTE_S) * 1000000u);
    }
}
