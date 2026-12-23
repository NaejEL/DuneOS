#include "hostapd_cli_core.h"

#include <stdio.h>
#include <string.h>

#include "duneos/hostapd_conf.h"

static int not_running(const hcli_env_t *e)
{
    e->err(e->ctx, "hostapd_cli: hostapd not running");
    return 1;
}

static int read_state(const hcli_env_t *e, char *buf, size_t cap)
{
    int n = e->read_state(e->ctx, buf, cap - 1);
    if (n < 0) return n;
    buf[n] = '\0';
    return n;
}

static bool state_ok(const char *text)
{
    char err[16];
    return hostapd_state_get(text, "error", err, sizeof(err)) != 0 || strcmp(err, "none") == 0;
}

static void print_state(const hcli_env_t *e, const char *text)
{
    char line[160];
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len);
        line[len] = '\0';
        if (len > 0) e->out(e->ctx, line);
        p += (nl ? (size_t)(nl - p) + 1 : strlen(p));
    }
}

static int cmd_status(const hcli_env_t *e)
{
    char text[HOSTAPD_STATE_MAX + 1];
    if (!e->running(e->ctx) || read_state(e, text, sizeof(text)) < 0) {
        return not_running(e);
    }
    print_state(e, text);
    return state_ok(text) ? 0 : 1;
}

static int cmd_all_sta(const hcli_env_t *e)
{
    char text[HOSTAPD_STATE_MAX + 1];
    if (!e->running(e->ctx) || read_state(e, text, sizeof(text)) < 0) {
        return not_running(e);
    }
    duneos_wifi_ap_client_t c[DUNEOS_WIFI_AP_MAX_STATIONS];
    int n = e->clients(e->ctx, c, DUNEOS_WIFI_AP_MAX_STATIONS);
    for (int i = 0; i < n; i++) {
        char line[40];
        snprintf(line, sizeof(line), "%02x:%02x:%02x:%02x:%02x:%02x", c[i].mac[0], c[i].mac[1],
                 c[i].mac[2], c[i].mac[3], c[i].mac[4], c[i].mac[5]);
        e->out(e->ctx, line);
        if (c[i].ip[0] != '\0') {
            snprintf(line, sizeof(line), "ip=%s", c[i].ip);
            e->out(e->ctx, line);
        }
    }
    return 0;
}

/* The daemon answers a verb by publishing its state with a new seq, even when nothing
 * changed, so a repeat of the same error is still told from a stale file. */
static int cmd_verb(const hcli_env_t *e, const char *verb, bool want_enabled, bool check_state)
{
    char text[HOSTAPD_STATE_MAX + 1];
    char before[16] = "";
    if (!e->running(e->ctx)) {
        return not_running(e);
    }
    if (read_state(e, text, sizeof(text)) >= 0) hostapd_state_get(text, "seq", before, sizeof(before));

    if (e->send_verb(e->ctx, verb) != 0) {
        return not_running(e);
    }

    uint32_t start = e->now_ms(e->ctx);
    for (;;) {
        char now[16];
        if (read_state(e, text, sizeof(text)) >= 0 && hostapd_state_get(text, "seq", now, sizeof(now)) == 0 &&
            strcmp(now, before) != 0) {
            break;
        }
        if ((uint32_t)(e->now_ms(e->ctx) - start) >= HCLI_WAIT_MS) {
            e->err(e->ctx, "hostapd_cli: no answer from hostapd");
            return 1;
        }
        e->sleep_ms(e->ctx, HCLI_POLL_MS);
    }

    char st[16] = "";
    hostapd_state_get(text, "state", st, sizeof(st));
    bool enabled = strcmp(st, "ENABLED") == 0;
    bool ok = state_ok(text) && (!check_state || enabled == want_enabled);
    if (ok) {
        e->out(e->ctx, "OK");
        return 0;
    }

    char v[HOSTAPD_ERR_MAX];
    char line[HOSTAPD_ERR_MAX + 16];
    if (hostapd_state_get(text, "error", v, sizeof(v)) == 0) {
        snprintf(line, sizeof(line), "error=%s", v);
        e->out(e->ctx, line);
    }
    if (hostapd_state_get(text, "detail", v, sizeof(v)) == 0 && v[0] != '\0') {
        snprintf(line, sizeof(line), "detail=%s", v);
        e->out(e->ctx, line);
    }
    if (hostapd_state_get(text, "owner", v, sizeof(v)) == 0 && strcmp(v, "0") != 0 && !state_ok(text)) {
        snprintf(line, sizeof(line), "owner=%s", v);
        e->out(e->ctx, line);
    }
    return 1;
}

static int usage(const hcli_env_t *e)
{
    e->err(e->ctx, HCLI_USAGE);
    return 1;
}

int hcli_run(const hcli_env_t *e, int argc, char **argv)
{
    int i = 1;
    if (i < argc && strcmp(argv[i], "-i") == 0) {
        if (i + 1 >= argc || strcmp(argv[i + 1], "ap0") != 0) {
            e->err(e->ctx, "hostapd_cli: the AP interface is ap0");
            return 1;
        }
        i += 2;
    } else if (i < argc && argv[i][0] == '-' && argv[i][1] != '\0') {
        char line[40];
        snprintf(line, sizeof(line), "hostapd_cli: invalid option -- '%c'", argv[i][1]);
        e->err(e->ctx, line);
        return usage(e);
    }
    if (i + 1 != argc) return usage(e);

    const char *cmd = argv[i];
    if (strcmp(cmd, "status") == 0) return cmd_status(e);
    if (strcmp(cmd, "all_sta") == 0) return cmd_all_sta(e);
    if (strcmp(cmd, "enable") == 0) return cmd_verb(e, "ENABLE", true, true);
    if (strcmp(cmd, "disable") == 0) return cmd_verb(e, "DISABLE", false, true);
    if (strcmp(cmd, "reload") == 0) return cmd_verb(e, "RELOAD", false, false);
    return usage(e);
}
