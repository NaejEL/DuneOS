#include "wpa_ctrl.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int wpa_parse_args(int argc, char **argv, wpa_args_t *a)
{
    memset(a, 0, sizeof *a);
    memcpy(a->ifname, WPA_DEFAULT_IF, sizeof WPA_DEFAULT_IF);
    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        char f = o[0] == '-' && o[1] && !o[2] ? o[1] : 0;
        if (f == 'B') { a->bad = 'B'; return -EINVAL; }
        char *dst = f == 'i' ? a->ifname : f == 'c' ? a->conf : NULL;
        size_t cap = f == 'i' ? sizeof a->ifname : sizeof a->conf;
        if (!dst || i + 1 >= argc || strlen(argv[i + 1]) >= cap) {
            a->bad = f ? f : '-';
            return -EINVAL;
        }
        memcpy(dst, argv[i + 1], strlen(argv[i + 1]) + 1);
        i++;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* replies                                                             */
/* ------------------------------------------------------------------ */

/* Appends one formatted piece at offset o and returns the new offset. A piece that does not
 * fit is dropped whole and the reply is full: every later call returns cap. */
static size_t addf(char *reply, size_t cap, size_t o, const char *fmt, ...)
{
    if (o >= cap) return cap;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(reply + o, cap - o, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= cap - o) {
        reply[o] = '\0';
        return cap;
    }
    return o + (size_t)n;
}

static int say(char *reply, size_t cap, const char *s)
{
    int n = snprintf(reply, cap, "%s", s);
    return n >= (int)cap ? (int)cap - 1 : n;
}

static int fmt_scan(char *reply, size_t cap, const duneos_wifi_bss_t *rows, int n)
{
    size_t o = addf(reply, cap, 0, "bssid / frequency / signal level / flags / ssid\n");
    for (int i = 0; i < n; i++) {
        const uint8_t *b = rows[i].bssid;
        o = addf(reply, cap, o, "%02x:%02x:%02x:%02x:%02x:%02x\t%d\t%d\t%s\t%s\n", b[0], b[1], b[2],
                 b[3], b[4], b[5], wpa_scan_freq(rows[i].channel), (int)rows[i].rssi,
                 wpa_scan_flags(rows[i].auth), rows[i].ssid);
    }
    return (int)strlen(reply);
}

static int fmt_status(char *reply, size_t cap, const wpa_status_t *st)
{
    int up = st->state != WPA_STATE_DOWN;
    size_t o = 0;
    if (up && st->ssid[0]) o = addf(reply, cap, o, "ssid=%s\n", st->ssid);
    if (up && st->id >= 0) o = addf(reply, cap, o, "id=%d\n", st->id);
    o = addf(reply, cap, o, "mode=station\nwpa_state=%s\n",
             st->state == WPA_STATE_UP ? "COMPLETED"
             : st->state == WPA_STATE_CONNECTING ? "ASSOCIATING" : "DISCONNECTED");
    if (st->state == WPA_STATE_UP && st->ip[0]) addf(reply, cap, o, "ip_address=%s\n", st->ip);
    return (int)strlen(reply);
}

/* ------------------------------------------------------------------ */
/* parsing a request                                                   */
/* ------------------------------------------------------------------ */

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

/* Splits off the next space-delimited word of *p (NUL-terminated in place). */
static char *word(char **p)
{
    char *s = *p;
    while (*s == ' ') s++;
    if (!*s) { *p = s; return NULL; }
    char *w = s;
    while (*s && *s != ' ') s++;
    if (*s) *s++ = '\0';
    *p = s;
    return w;
}

static void get_status(const wpa_ctrl_ops_t *ops, wpa_status_t *st)
{
    memset(st, 0, sizeof *st);
    st->id = -1;
    ops->status(ops->ctx, st);
}

enum { V_PING, V_STATUS, V_SCAN, V_RESULTS, V_PASSIVE, V_LIST, V_ADD, V_SAVE, V_DISCONNECT,
       V_RECONNECT, V_SET, V_GET, V_SELECT, V_ENABLE, V_DISABLE, V_REMOVE, V_COUNT };

static const char VERBS[] =
    "PING\0STATUS\0SCAN\0SCAN_RESULTS\0DUNEOS_SURVEY_PASSIVE\0LIST_NETWORKS\0ADD_NETWORK\0"
    "SAVE_CONFIG\0DISCONNECT\0RECONNECT\0SET_NETWORK\0GET_NETWORK\0SELECT_NETWORK\0"
    "ENABLE_NETWORK\0DISABLE_NETWORK\0REMOVE_NETWORK";

static int verb_id(const char *w)
{
    const char *v = VERBS;
    for (int i = 0; i < V_COUNT; i++, v += strlen(v) + 1)
        if (strcmp(w, v) == 0) return i;
    return -1;
}

static int do_list(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, char *reply, size_t cap)
{
    wpa_status_t st;
    get_status(ops, &st);
    int cur = st.state == WPA_STATE_UP ? st.id : -1;
    size_t o = addf(reply, cap, 0, "network id / ssid / bssid / flags\n");
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        wpa_net_t *n = wpa_conf_net(c, i);
        if (n)
            o = addf(reply, cap, o, "%d\t%s\tany\t%s%s\n", i, n->ssid, i == cur ? "[CURRENT]" : "",
                     n->disabled ? "[DISABLED]" : "");
    }
    return (int)strlen(reply);
}

static int exec_line(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, char *buf, char *reply, size_t cap)
{
    char *p = buf;
    char *vw = word(&p);
    int v = vw ? verb_id(vw) : -1;
    int ok = 0;
    if (v < 0) return say(reply, cap, "UNKNOWN COMMAND");

    switch (v) {
    case V_PING:
        return say(reply, cap, "PONG");
    case V_STATUS: {
        wpa_status_t st;
        get_status(ops, &st);
        return fmt_status(reply, cap, &st);
    }
    case V_SCAN: {
        int e = ops->scan(ops->ctx);
        if (e == -EBUSY) return say(reply, cap, "FAIL-BUSY");
        ok = e == 0;
        break;
    }
    case V_RESULTS:
    case V_PASSIVE: {
        duneos_wifi_bss_t rows[WPA_MAX_ROWS];
        int n = ops->survey(ops->ctx, v == V_PASSIVE, rows, WPA_MAX_ROWS);
        if (n >= 0) return fmt_scan(reply, cap, rows, n);
        break;
    }
    case V_LIST:
        return do_list(c, ops, reply, cap);
    case V_ADD: {
        int nid = wpa_conf_add(c);
        if (nid < 0) break;
        snprintf(reply, cap, "%d", nid);
        return (int)strlen(reply);
    }
    case V_SAVE:
        if (c->update_config && ops->save(ops->ctx, c) == 0) {
            for (int i = 0; i < WPA_CONF_MAX_NETS; i++)
                if (c->net[i].used && c->net[i].ssid[0] && !c->net[i].temp && wpa_net_ready(&c->net[i]))
                    c->net[i].persisted = 1;
            ok = 1;
        }
        break;
    case V_DISCONNECT:
        ops->disconnect(ops->ctx);
        ok = 1;
        break;
    case V_RECONNECT:
        ops->reconnect(ops->ctx);
        ok = 1;
        break;
    default: {
        int id = 0;
        char *ids = word(&p);
        if (!ids || parse_id(ids, &id) != 0 || id >= WPA_CONF_MAX_NETS || !c->net[id].used) break;
        wpa_net_t *n = &c->net[id];

        if (v == V_SET) {
            char *var = word(&p);
            while (*p == ' ') p++;
            ok = var && *p && wpa_net_set(n, var, p) == 0;
        } else if (v == V_GET) {
            char *var = word(&p);
            char val[WPA_PSK_CAP + 4];
            if (var && wpa_net_get(n, var, val, sizeof val) == 0) return say(reply, cap, val);
        } else if (v == V_SELECT) {
            if (!wpa_net_ready(n) || n->disabled) break;
            int temp = n->temp && !n->persisted;
            int e = ops->select_net(ops->ctx, id, temp);
            if (e != 0 && temp) wpa_conf_remove(c, id);
            ok = e == 0;
        } else if (v == V_REMOVE) {
            ok = wpa_conf_remove(c, id) == 0;
        } else if (n->ssid[0]) {
            n->disabled = v == V_DISABLE;
            ok = 1;
        }
        break;
    }
    }
    return say(reply, cap, ok ? "OK" : "FAIL");
}

int wpa_ctrl_exec(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, const char *line, char *reply, size_t cap)
{
    char buf[WPA_PSK_CAP + WPA_SSID_CAP + 40];
    if (strlen(line) >= sizeof buf) return say(reply, cap, "FAIL");
    memcpy(buf, line, strlen(line) + 1);
    int rc = exec_line(c, ops, buf, reply, cap);
    wpa_conf_wipe(buf, sizeof buf);
    return rc;
}

const char *wpa_conf_source(const char *data, int (*exists)(const char *path))
{
    return exists(data) ? data : exists(WPA_RUN_CONF) ? WPA_RUN_CONF : WPA_ETC_CONF;
}

int wpa_ctrl_pick(const wpa_conf_t *conf, const char *const *ssids, int n)
{
    int best = -1, best_prio = 0;
    for (int i = 0; i < n; i++) {
        for (int k = 0; k < WPA_CONF_MAX_NETS; k++) {
            const wpa_net_t *net = &conf->net[k];
            if (!net->used || !net->ssid[0] || net->disabled || !wpa_net_ready(net)) continue;
            if (strcmp(net->ssid, ssids[i]) != 0) continue;
            int prio = net->has_priority ? net->priority : 0;
            if (best < 0 || prio > best_prio) {
                best = k;
                best_prio = prio;
            }
        }
    }
    return best;
}

int wpa_ctrl_forget_temp(wpa_conf_t *conf)
{
    return wpa_ctrl_forget_temp_but(conf, -1);
}

int wpa_ctrl_forget_temp_but(wpa_conf_t *conf, int keep)
{
    int found = 0;
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        if (i == keep || !conf->net[i].used || !conf->net[i].temp) continue;
        wpa_conf_remove(conf, i);
        found = 1;
    }
    return found;
}

int wpa_ctrl_joinable(const wpa_conf_t *conf)
{
    int n = 0;
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        const wpa_net_t *net = &conf->net[i];
        if (net->used && net->ssid[0] && !net->disabled && wpa_net_ready(net)) n++;
    }
    return n;
}
