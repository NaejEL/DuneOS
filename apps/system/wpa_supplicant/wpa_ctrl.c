#include "wpa_ctrl.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int wpa_parse_args(int argc, char **argv, wpa_args_t *a)
{
    memset(a, 0, sizeof *a);
    snprintf(a->ifname, sizeof a->ifname, "%s", WPA_DEFAULT_IF);
    for (int i = 1; i < argc; i++) {
        const char *o = argv[i];
        if (o[0] != '-' || o[1] == '\0' || o[2] != '\0') {
            a->bad = o[0] == '-' && o[1] ? o[1] : '-';
            return -EINVAL;
        }
        if (o[1] == 'B') continue;
        if (o[1] != 'i' && o[1] != 'c') {
            a->bad = o[1];
            return -EINVAL;
        }
        if (i + 1 >= argc) {
            a->bad = '-';
            return -EINVAL;
        }
        const char *v = argv[++i];
        if (o[1] == 'i') {
            if (strlen(v) >= sizeof a->ifname) { a->bad = 'i'; return -EINVAL; }
            snprintf(a->ifname, sizeof a->ifname, "%s", v);
        } else {
            if (strlen(v) >= sizeof a->conf) { a->bad = 'c'; return -EINVAL; }
            snprintf(a->conf, sizeof a->conf, "%s", v);
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* reply writer                                                        */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *buf;
    size_t cap;
    size_t o;
} rep_t;

static void rep_str(rep_t *r, const char *s)
{
    size_t n = strlen(s);
    if (r->o + n >= r->cap) n = r->cap - 1 - r->o;
    memcpy(r->buf + r->o, s, n);
    r->o += n;
    r->buf[r->o] = '\0';
}

static int rep_done(rep_t *r)
{
    return (int)r->o;
}

static int say(char *reply, size_t cap, const char *s)
{
    rep_t r = { reply, cap, 0 };
    reply[0] = '\0';
    rep_str(&r, s);
    return rep_done(&r);
}

#define OK(reply, cap)   say((reply), (cap), "OK")
#define FAIL(reply, cap) say((reply), (cap), "FAIL")

/* ------------------------------------------------------------------ */
/* formats                                                             */
/* ------------------------------------------------------------------ */

static void fmt_scan(char *reply, size_t cap, const wpa_bss_row_t *rows, int n)
{
    rep_t r = { reply, cap, 0 };
    reply[0] = '\0';
    rep_str(&r, "bssid / frequency / signal level / flags / ssid\n");
    for (int i = 0; i < n; i++) {
        char row[128];
        snprintf(row, sizeof row, "%02x:%02x:%02x:%02x:%02x:%02x\t%d\t%d\t%s\t%s\n", rows[i].bssid[0],
                 rows[i].bssid[1], rows[i].bssid[2], rows[i].bssid[3], rows[i].bssid[4],
                 rows[i].bssid[5], wpa_scan_freq(rows[i].channel), (int)rows[i].rssi,
                 wpa_scan_flags(rows[i].auth), rows[i].ssid);
        if (r.o + strlen(row) >= cap) break;
        rep_str(&r, row);
    }
}

static void fmt_status(char *reply, size_t cap, const wpa_status_t *st)
{
    rep_t r = { reply, cap, 0 };
    reply[0] = '\0';
    char line[64];
    if (st->state != WPA_STATE_DOWN && st->ssid[0]) {
        snprintf(line, sizeof line, "ssid=%s\n", st->ssid);
        rep_str(&r, line);
    }
    if (st->state != WPA_STATE_DOWN && st->id >= 0) {
        snprintf(line, sizeof line, "id=%d\n", st->id);
        rep_str(&r, line);
    }
    rep_str(&r, "mode=station\n");
    snprintf(line, sizeof line, "wpa_state=%s\n",
             st->state == WPA_STATE_UP ? "COMPLETED"
             : st->state == WPA_STATE_CONNECTING ? "ASSOCIATING" : "DISCONNECTED");
    rep_str(&r, line);
    if (st->state == WPA_STATE_UP && st->ip[0]) {
        snprintf(line, sizeof line, "ip_address=%s\n", st->ip);
        rep_str(&r, line);
    }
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

static int connected_id(const wpa_ctrl_ops_t *ops)
{
    wpa_status_t st;
    memset(&st, 0, sizeof st);
    st.id = -1;
    ops->status(ops->ctx, &st);
    return st.state == WPA_STATE_UP ? st.id : -1;
}

static int do_list(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, char *reply, size_t cap)
{
    rep_t r = { reply, cap, 0 };
    reply[0] = '\0';
    rep_str(&r, "network id / ssid / bssid / flags\n");
    int cur = connected_id(ops);
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        wpa_net_t *n = wpa_conf_net(c, i);
        if (!n) continue;
        char row[96];
        snprintf(row, sizeof row, "%d\t%s\tany\t%s%s\n", i, n->ssid, i == cur ? "[CURRENT]" : "",
                 n->disabled ? "[DISABLED]" : "");
        if (r.o + strlen(row) >= cap) break;
        rep_str(&r, row);
    }
    return rep_done(&r);
}

static int exec_line(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, char *buf, char *reply, size_t cap)
{
    char *p = buf;
    char *verb = word(&p);
    int rc = 0, id = -1;
    if (!verb) return say(reply, cap, "UNKNOWN COMMAND");

    if (strcmp(verb, "PING") == 0) rc = say(reply, cap, "PONG");
    else if (strcmp(verb, "STATUS") == 0) {
        wpa_status_t st;
        memset(&st, 0, sizeof st);
        st.id = -1;
        ops->status(ops->ctx, &st);
        fmt_status(reply, cap, &st);
        rc = (int)strlen(reply);
    } else if (strcmp(verb, "SCAN") == 0) {
        int e = ops->scan(ops->ctx);
        rc = e == 0 ? OK(reply, cap) : e == -EBUSY ? say(reply, cap, "FAIL-BUSY") : FAIL(reply, cap);
    } else if (strcmp(verb, "SCAN_RESULTS") == 0 || strcmp(verb, "DUNEOS_SURVEY_PASSIVE") == 0) {
        wpa_bss_row_t rows[WPA_MAX_ROWS];
        int n = ops->survey(ops->ctx, strcmp(verb, "SCAN_RESULTS") != 0, rows, WPA_MAX_ROWS);
        if (n < 0) rc = FAIL(reply, cap);
        else {
            fmt_scan(reply, cap, rows, n);
            rc = (int)strlen(reply);
        }
    } else if (strcmp(verb, "LIST_NETWORKS") == 0) rc = do_list(c, ops, reply, cap);
    else if (strcmp(verb, "ADD_NETWORK") == 0) {
        int nid = wpa_conf_add(c);
        if (nid < 0) rc = FAIL(reply, cap);
        else {
            char t[12];
            snprintf(t, sizeof t, "%d", nid);
            rc = say(reply, cap, t);
        }
    } else if (strcmp(verb, "SAVE_CONFIG") == 0) {
        if (!c->update_config) rc = FAIL(reply, cap);
        else if (ops->save(ops->ctx, c) != 0) rc = FAIL(reply, cap);
        else {
            for (int i = 0; i < WPA_CONF_MAX_NETS; i++)
                if (c->net[i].used && c->net[i].ssid[0] && !c->net[i].temp && wpa_net_ready(&c->net[i]))
                    c->net[i].persisted = 1;
            rc = OK(reply, cap);
        }
    } else if (strcmp(verb, "DISCONNECT") == 0) {
        ops->disconnect(ops->ctx);
        rc = OK(reply, cap);
    } else if (strcmp(verb, "RECONNECT") == 0) {
        ops->reconnect(ops->ctx);
        rc = OK(reply, cap);
    } else if (strcmp(verb, "SET_NETWORK") == 0 || strcmp(verb, "GET_NETWORK") == 0 ||
               strcmp(verb, "SELECT_NETWORK") == 0 || strcmp(verb, "ENABLE_NETWORK") == 0 ||
               strcmp(verb, "DISABLE_NETWORK") == 0 || strcmp(verb, "REMOVE_NETWORK") == 0) {
        char *ids = word(&p);
        if (!ids || parse_id(ids, &id) != 0 || id >= WPA_CONF_MAX_NETS) return FAIL(reply, cap);
        wpa_net_t *n = &c->net[id];
        int is_set = verb[0] == 'S' && verb[1] == 'E' && verb[2] == 'T';
        int is_select = strcmp(verb, "SELECT_NETWORK") == 0;

        if (!n->used) return FAIL(reply, cap);

        if (is_set) {
            char *var = word(&p);
            while (*p == ' ') p++;
            if (!var || !*p) return FAIL(reply, cap);
            int e = wpa_net_set(n, var, p);
            rc = e == 0 ? OK(reply, cap) : FAIL(reply, cap);
        } else if (strcmp(verb, "GET_NETWORK") == 0) {
            char *var = word(&p);
            char v[WPA_PSK_CAP + 4];
            if (!var || wpa_net_get(n, var, v, sizeof v) != 0) rc = FAIL(reply, cap);
            else rc = say(reply, cap, v);
        } else if (is_select) {
            if (!wpa_net_ready(n) || n->disabled) return FAIL(reply, cap);
            int temp = !n->persisted && n->key_mgmt == WPA_KM_NONE;
            n->temp = (uint8_t)temp;
            int e = ops->select_net(ops->ctx, id, temp);
            if (e != 0 && temp) wpa_conf_remove(c, id);
            rc = e == 0 ? OK(reply, cap) : FAIL(reply, cap);
        } else if (strcmp(verb, "ENABLE_NETWORK") == 0) {
            if (!n->ssid[0]) return FAIL(reply, cap);
            n->disabled = 0;
            rc = OK(reply, cap);
        } else if (strcmp(verb, "DISABLE_NETWORK") == 0) {
            if (!n->ssid[0]) return FAIL(reply, cap);
            n->disabled = 1;
            rc = OK(reply, cap);
        } else {
            rc = wpa_conf_remove(c, id) == 0 ? OK(reply, cap) : FAIL(reply, cap);
        }
    } else {
        rc = say(reply, cap, "UNKNOWN COMMAND");
    }
    return rc;
}

int wpa_ctrl_exec(wpa_conf_t *c, const wpa_ctrl_ops_t *ops, const char *line, char *reply, size_t cap)
{
    char buf[WPA_PSK_CAP + WPA_SSID_CAP + 40];
    if (strlen(line) >= sizeof buf) return FAIL(reply, cap);
    memcpy(buf, line, strlen(line) + 1);
    int rc = exec_line(c, ops, buf, reply, cap);
    wpa_conf_wipe(buf, sizeof buf);
    return rc;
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
    int found = 0;
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        if (!conf->net[i].used || !conf->net[i].temp) continue;
        wpa_conf_remove(conf, i);
        found = 1;
    }
    return found;
}

int wpa_ctrl_joinable(const wpa_conf_t *conf)
{
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        const wpa_net_t *n = &conf->net[i];
        if (n->used && n->ssid[0] && !n->disabled && wpa_net_ready(n)) return 1;
    }
    return 0;
}
