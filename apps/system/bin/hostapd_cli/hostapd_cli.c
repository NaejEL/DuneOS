/*
 * hostapd_cli — talks to the hostapd daemon (Linux hostapd_cli, a subset).
 *
 *   hostapd_cli [-i ap0] status|all_sta|enable|disable|reload
 *
 * The daemon takes its verbs over duneos_send and publishes /tmp/state/hostapd; the
 * logic is in hostapd_cli_core.c. It takes and prints no passphrase.
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/hostapd_conf.h"
#include "duneos/libdune.h"
#include "hostapd_cli_core.h"

#define SLOTS_MAX 16

extern void duneos_exit(int code);
extern int usleep(unsigned int usec);

static int env_read_state(void *ctx, char *buf, size_t cap)
{
    (void)ctx;
    int fd = open(HOSTAPD_STATE_PATH, O_RDONLY);
    if (fd < 0) return -1;
    int n = (int)read(fd, buf, cap);
    close(fd);
    return n < 0 ? -1 : n;
}

static int env_running(void *ctx)
{
    (void)ctx;
    duneos_slot_info_t slots[SLOTS_MAX];
    int n = duneos_supervisor_list_slots(slots, SLOTS_MAX);
    for (int i = 0; i < n; i++) {
        if (slots[i].active && strcmp(slots[i].name, "hostapd") == 0) return 1;
    }
    return 0;
}

static int env_send_verb(void *ctx, const char *verb)
{
    (void)ctx;
    return duneos_send("hostapd", verb, strlen(verb) + 1) < 0 ? -1 : 0;
}

static int env_clients(void *ctx, duneos_wifi_ap_client_t *out, int max)
{
    (void)ctx;
    return duneos_wifi_ap_clients(out, max);
}

static uint32_t env_now_ms(void *ctx)
{
    (void)ctx;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static void env_sleep_ms(void *ctx, unsigned ms)
{
    (void)ctx;
    usleep(ms * 1000u);
}

static void env_out(void *ctx, const char *line)
{
    (void)ctx;
    write(STDOUT_FILENO, line, strlen(line));
    write(STDOUT_FILENO, "\r\n", 2);
}

static void env_err(void *ctx, const char *line)
{
    (void)ctx;
    write(STDERR_FILENO, line, strlen(line));
    write(STDERR_FILENO, "\r\n", 2);
}

void app_main(void)
{
    char buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[8];
    char *cwd;
    int argc = duneos_bin_args(buf, sizeof(buf), &cwd, argv, 8);

    static const hcli_env_t env = {
        .running    = env_running,
        .read_state = env_read_state,
        .send_verb  = env_send_verb,
        .clients    = env_clients,
        .now_ms     = env_now_ms,
        .sleep_ms   = env_sleep_ms,
        .out        = env_out,
        .err        = env_err,
    };
    int rc = hcli_run(&env, argc, argv);
    if (rc != 0) duneos_exit(rc);
}
