#include "wpa_cli_cli.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name; wpa_kind_t kind; int args; } k_cmds[] = {
    { "scan",            WPA_SCAN,           0 },
    { "scan_results",    WPA_SCAN_RESULTS,   0 },
    { "status",          WPA_STATUS,         0 },
    { "list_networks",   WPA_LIST_NETWORKS,  0 },
    { "add_network",     WPA_ADD_NETWORK,    0 },
    { "set_network",     WPA_SET_NETWORK,    3 },
    { "get_network",     WPA_GET_NETWORK,    2 },
    { "select_network",  WPA_SELECT_NETWORK, 1 },
    { "enable_network",  WPA_ENABLE_NETWORK, 1 },
    { "remove_network",  WPA_REMOVE_NETWORK, 1 },
    { "save_config",     WPA_SAVE_CONFIG,    0 },
    { "disconnect",      WPA_DISCONNECT,     0 },
    { "reconnect",       WPA_RECONNECT,      0 },
};

static int parse_id(const char *s, int *out)
{
    if (!*s) return -1;
    int v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > 1000) return -1;
        v = v * 10 + (*s - '0');
    }
    *out = v;
    return 0;
}

void wpa_parse(int argc, char **argv, wpa_cmd_t *c)
{
    memset(c, 0, sizeof *c);
    c->kind = WPA_BAD_USAGE;
    int i = 1;
    if (i < argc && strcmp(argv[i], "-i") == 0) {
        if (i + 1 >= argc) return;
        if (strcmp(argv[i + 1], WPA_IFNAME) != 0) {
            c->kind = WPA_BAD_IFACE;
            c->word = argv[i + 1];
            return;
        }
        i += 2;
    }
    if (i >= argc) return;

    for (size_t k = 0; k < sizeof k_cmds / sizeof k_cmds[0]; k++) {
        if (strcmp(argv[i], k_cmds[k].name) != 0) continue;
        int args = k_cmds[k].args;
        if (argc - i - 1 != args) return;
        c->kind = k_cmds[k].kind;
        if (args >= 1 && parse_id(argv[i + 1], &c->id) != 0) {
            c->kind = WPA_BAD_USAGE;
            return;
        }
        if (args >= 2) c->var = argv[i + 2];
        if (args >= 3) c->value = argv[i + 3];
        return;
    }
    c->kind = WPA_BAD_COMMAND;
    c->word = argv[i];
}

/* A value may arrive with one pair of double quotes, as wpa_cli takes it. Returns the
 * length of the text inside, or -1 for an unbalanced quote. */
static int unquote(const char *v, char *out, size_t cap)
{
    size_t n = strlen(v);
    if (n >= 2 && v[0] == '"' && v[n - 1] == '"') {
        v++;
        n -= 2;
    } else if (n >= 1 && (v[0] == '"' || v[n - 1] == '"')) {
        return -1;
    }
    if (n >= cap) return -1;
    memcpy(out, v, n);
    out[n] = '\0';
    return (int)n;
}

static int is_hex64(const char *s)
{
    if (strlen(s) != 64) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))) return 0;
    return 1;
}

int wpa_net_add(known_net_t *nets, int *n, int max)
{
    (void)nets;
    return *n < max ? 0 : -ENOSPC;
}

int wpa_net_set(known_net_t *nets, int *n, int id, const char *var, const char *value)
{
    if (id > *n || id >= KNOWN_YAML_MAX_NETS) return -ENOENT;
    char v[KNOWN_YAML_PSK_CAP + 4];

    if (strcmp(var, "ssid") == 0) {
        int len = unquote(value, v, sizeof v);
        if (len < 1 || len >= KNOWN_YAML_SSID_CAP) return -EINVAL;
        if (id == *n) {
            memset(&nets[id], 0, sizeof nets[id]);
            (*n)++;
        }
        memcpy(nets[id].ssid, v, (size_t)len + 1);
        return 0;
    }
    if (id == *n) return -ENOENT;

    if (strcmp(var, "psk") == 0) {
        int len = unquote(value, v, sizeof v);
        int quoted = value[0] == '"';
        if (len < 0) return -EINVAL;
        if (quoted ? (len < 8 || len > 63) : !is_hex64(v)) return -EINVAL;
        if (len >= KNOWN_YAML_PSK_CAP) return -EINVAL;
        memcpy(nets[id].psk, v, (size_t)len + 1);
        return 0;
    }
    if (strcmp(var, "key_mgmt") == 0) {
        if (strcmp(value, "NONE") == 0) {
            nets[id].psk[0] = '\0';
            return 0;
        }
        return strcmp(value, "WPA-PSK") == 0 ? 0 : -EINVAL;
    }
    return -EINVAL;
}

int wpa_net_remove(known_net_t *nets, int *n, int id)
{
    if (id < 0 || id >= *n) return -ENOENT;
    for (int i = id; i + 1 < *n; i++) nets[i] = nets[i + 1];
    (*n)--;
    return 0;
}

int wpa_net_get(const known_net_t *nets, int n, int id, const char *var, char *out, size_t cap)
{
    if (id < 0 || id >= n) return -ENOENT;
    if (strcmp(var, "psk") == 0) return -EPERM;
    if (strcmp(var, "ssid") == 0) {
        snprintf(out, cap, "\"%s\"", nets[id].ssid);
        return 0;
    }
    if (strcmp(var, "key_mgmt") == 0) {
        snprintf(out, cap, "%s", nets[id].psk[0] ? "WPA-PSK" : "NONE");
        return 0;
    }
    return -EINVAL;
}

void wpa_fmt_list(const known_net_t *nets, int n, void (*say)(const char *line, void *ctx), void *ctx)
{
    say("network id / ssid / bssid / flags", ctx);
    for (int i = 0; i < n; i++) {
        char line[96];
        snprintf(line, sizeof line, "%d\t%s\tany\t", i, nets[i].ssid);
        say(line, ctx);
    }
}

void wpa_fmt_scan_header(void (*say)(const char *line, void *ctx), void *ctx)
{
    say("bssid / frequency / signal level / flags / ssid", ctx);
}

void wpa_fmt_scan_row(const char *ssid, int rssi_dbm, int channel, int secured,
                      char *out, size_t cap)
{
    int mhz = channel >= 1 && channel <= 13 ? 2407 + 5 * channel : channel == 14 ? 2484 : 0;
    snprintf(out, cap, "00:00:00:00:00:00\t%d\t%d\t%s\t%s", mhz, rssi_dbm,
             secured ? "[WPA2-PSK-CCMP][ESS]" : "[ESS]", ssid);
}

void wpa_fmt_status(int state, const char *ssid, const char *ip,
                    void (*say)(const char *line, void *ctx), void *ctx)
{
    char line[96];
    snprintf(line, sizeof line, "wpa_state=%s",
             state == 2 ? "COMPLETED" : state == 1 ? "ASSOCIATING" : "DISCONNECTED");
    say(line, ctx);
    if (state != 0 && ssid && ssid[0]) {
        snprintf(line, sizeof line, "ssid=%s", ssid);
        say(line, ctx);
    }
    if (state == 2 && ip && ip[0]) {
        snprintf(line, sizeof line, "ip_address=%s", ip);
        say(line, ctx);
    }
}

static int ok(const wpa_env_t *e)
{
    e->say("OK", e->ctx);
    return WPA_EXIT_OK;
}

static int fail(const wpa_env_t *e)
{
    e->say("FAIL", e->ctx);
    return WPA_EXIT_FAIL;
}

static int send_ok(const wpa_env_t *e, const char *cmd)
{
    return e->send(cmd, e->ctx) == 0 ? ok(e) : WPA_EXIT_FAIL;
}

static int do_net(const wpa_cmd_t *c, const wpa_env_t *e)
{
    known_net_t nets[KNOWN_YAML_MAX_NETS];
    int n = 0;
    e->load(nets, &n, e->ctx);

    switch (c->kind) {
    case WPA_LIST_NETWORKS:
        wpa_fmt_list(nets, n, e->say, e->ctx);
        return WPA_EXIT_OK;
    case WPA_ADD_NETWORK: {
        int held = e->pending(0, e->ctx);
        if (held < 0) {
            e->err("cannot read the pending-network counter", e->ctx);
            return fail(e);
        }
        if (wpa_net_add(nets, &n, KNOWN_YAML_MAX_NETS - held) != 0) return fail(e);
        char id[12];
        snprintf(id, sizeof id, "%d", n + held);
        if (e->pending(1, e->ctx) < 0) {
            e->err("cannot record the pending network", e->ctx);
            return fail(e);
        }
        e->say(id, e->ctx);
        return WPA_EXIT_OK;
    }
    case WPA_SET_NETWORK: {
        int before = n;
        if (wpa_net_set(nets, &n, c->id, c->var, c->value) != 0) return fail(e);
        int rc = e->save(nets, n, e->ctx);
        if (rc < 0) {
            char m[80];
            snprintf(m, sizeof m, "cannot update known.yaml: %s", strerror(-rc));
            e->err(m, e->ctx);
            return fail(e);
        }
        if (n > before) e->pending(-1, e->ctx);
        return ok(e);
    }
    case WPA_GET_NETWORK: {
        char v[KNOWN_YAML_PSK_CAP];
        if (wpa_net_get(nets, n, c->id, c->var, v, sizeof v) != 0) return fail(e);
        e->say(v, e->ctx);
        return WPA_EXIT_OK;
    }
    case WPA_SELECT_NETWORK: {
        if (c->id >= n) return fail(e);
        char line[48];
        snprintf(line, sizeof line, "JOIN %s", nets[c->id].ssid);
        return send_ok(e, line);
    }
    case WPA_ENABLE_NETWORK:
        return c->id < n ? ok(e) : fail(e);
    case WPA_REMOVE_NETWORK:
        if (wpa_net_remove(nets, &n, c->id) != 0) return fail(e);
        return e->save(nets, n, e->ctx) < 0 ? fail(e) : ok(e);
    case WPA_SAVE_CONFIG:
        return ok(e);
    default:
        return WPA_EXIT_USAGE;
    }
}

int wpa_exec(const wpa_cmd_t *c, const wpa_env_t *e)
{
    char m[64];
    switch (c->kind) {
    case WPA_BAD_IFACE:
        snprintf(m, sizeof m, "%s: No such device", c->word);
        e->err(m, e->ctx);
        return WPA_EXIT_FAIL;
    case WPA_BAD_COMMAND:
        snprintf(m, sizeof m, "unknown command '%s'", c->word);
        e->err(m, e->ctx);
        return WPA_EXIT_USAGE;
    case WPA_BAD_USAGE:
        e->err(WPA_USAGE, e->ctx);
        return WPA_EXIT_USAGE;
    case WPA_SCAN:
        if (e->send("SCAN", e->ctx) != 0) return WPA_EXIT_FAIL;
        if (e->scan_wait(e->ctx) != 0) {
            e->err("scan timed out", e->ctx);
            return fail(e);
        }
        return ok(e);
    case WPA_SCAN_RESULTS:
        wpa_fmt_scan_header(e->say, e->ctx);
        e->scan_results(e->ctx);
        return WPA_EXIT_OK;
    case WPA_STATUS:
        if (e->send("STATUS", e->ctx) != 0) return WPA_EXIT_FAIL;
        e->status(e->ctx);
        return WPA_EXIT_OK;
    case WPA_DISCONNECT:
        return send_ok(e, "DISCONNECT");
    case WPA_RECONNECT:
        return send_ok(e, "RECONNECT");
    default:
        return do_net(c, e);
    }
}
