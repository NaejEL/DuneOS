#include "duneos/wpa_conf.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

void wpa_conf_wipe(void *buf, size_t len)
{
    volatile unsigned char *p = buf;
    for (size_t i = 0; i < len; i++) p[i] = 0;
}

void wpa_conf_init(wpa_conf_t *c)
{
    memset(c, 0, sizeof *c);
}

static int is_hex64(const char *s)
{
    if (strlen(s) != 64) return 0;
    for (; *s; s++)
        if (!((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f') || (*s >= 'A' && *s <= 'F'))) return 0;
    return 1;
}

/* The text inside one pair of double quotes: its length, or -1 when value is not quoted. */
static int unquote(const char *v, char *out, size_t cap)
{
    size_t n = strlen(v);
    if (n < 2 || v[0] != '"' || v[n - 1] != '"') return -1;
    n -= 2;
    if (n >= cap) return -1;
    memcpy(out, v + 1, n);
    out[n] = '\0';
    return (int)n;
}

static int has_bad_char(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == '"' || *s == 0x7f) return 1;
    return 0;
}

static int parse_int(const char *s, int lo, int hi, int *out)
{
    int neg = 0;
    if (*s == '-') { neg = 1; s++; }
    if (!*s) return -1;
    int v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -1;
        v = v * 10 + (*s - '0');
        if (v > 100000) return -1;
    }
    if (neg) v = -v;
    if (v < lo || v > hi) return -1;
    *out = v;
    return 0;
}

int wpa_net_set(wpa_net_t *n, const char *var, const char *value)
{
    char v[WPA_PSK_CAP + 2];
    int len, num;

    if (strcmp(var, "ssid") == 0) {
        len = unquote(value, v, WPA_SSID_CAP);
        if (len < 1 || has_bad_char(v)) return -EINVAL;
        memcpy(n->ssid, v, (size_t)len + 1);
        return 0;
    }
    if (strcmp(var, "psk") == 0) {
        if (value[0] == '"') {
            len = unquote(value, v, WPA_PSK_CAP);
            if (len < 8 || len > 63 || has_bad_char(v)) return -EINVAL;
        } else {
            if (!is_hex64(value)) return -EINVAL;
            len = 64;
            memcpy(v, value, 65);
        }
        memcpy(n->psk, v, (size_t)len + 1);
        n->has_psk = 1;
        wpa_conf_wipe(v, sizeof v);
        return 0;
    }
    if (strcmp(var, "key_mgmt") == 0) {
        if (strcmp(value, "WPA-PSK") == 0) n->key_mgmt = WPA_KM_PSK;
        else if (strcmp(value, "SAE") == 0) n->key_mgmt = WPA_KM_SAE;
        else if (strcmp(value, "NONE") == 0) n->key_mgmt = WPA_KM_NONE;
        else return -EINVAL;
        return 0;
    }
    if (strcmp(var, "priority") == 0) {
        if (parse_int(value, -9999, 9999, &num) != 0) return -EINVAL;
        n->priority = (int16_t)num;
        n->has_priority = 1;
        return 0;
    }
    if (strcmp(var, "scan_ssid") == 0) {
        if (parse_int(value, 0, 1, &num) != 0) return -EINVAL;
        n->scan_ssid = (uint8_t)num;
        return 0;
    }
    if (strcmp(var, "disabled") == 0) {
        if (parse_int(value, 0, 1, &num) != 0) return -EINVAL;
        n->disabled = (uint8_t)num;
        return 0;
    }
    return -EINVAL;
}

static const char *km_name(uint8_t km)
{
    return km == WPA_KM_PSK ? "WPA-PSK" : km == WPA_KM_SAE ? "SAE" : km == WPA_KM_NONE ? "NONE" : NULL;
}

int wpa_net_get(const wpa_net_t *n, const char *var, char *out, size_t cap)
{
    if (strcmp(var, "psk") == 0) return -EPERM;
    int w;
    if (strcmp(var, "ssid") == 0) w = snprintf(out, cap, "\"%s\"", n->ssid);
    else if (strcmp(var, "key_mgmt") == 0) {
        const char *k = km_name(n->key_mgmt);
        if (!k) return -EINVAL;
        w = snprintf(out, cap, "%s", k);
    } else if (strcmp(var, "priority") == 0) {
        if (!n->has_priority) return -EINVAL;
        w = snprintf(out, cap, "%d", (int)n->priority);
    } else if (strcmp(var, "scan_ssid") == 0) w = snprintf(out, cap, "%d", (int)n->scan_ssid);
    else if (strcmp(var, "disabled") == 0) w = snprintf(out, cap, "%d", (int)n->disabled);
    else return -EINVAL;
    return w > 0 && (size_t)w < cap ? 0 : -EINVAL;
}

int wpa_net_ready(const wpa_net_t *n)
{
    return n->used && n->ssid[0] && (n->has_psk || n->key_mgmt == WPA_KM_NONE);
}

/* ------------------------------------------------------------------ */
/* parse                                                               */
/* ------------------------------------------------------------------ */

static int fail(wpa_conf_err_t *err, int line, const char *key, const char *why)
{
    if (err) {
        err->line = line;
        snprintf(err->key, sizeof err->key, "%s", key ? key : "");
        snprintf(err->why, sizeof err->why, "%s", why);
    }
    return -EINVAL;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r')) s[--n] = '\0';
    return s;
}

typedef struct {
    wpa_conf_t *c;
    int         line_no;
    int         in_net;
    int         net_line;
} parser_t;

/* One line of the file, modified in place. */
static int feed_line(parser_t *ps, char *line, int too_long, wpa_conf_err_t *err)
{
    wpa_conf_t *c = ps->c;
    ps->line_no++;
    char *s = trim(line);
    if (*s == '\0' || *s == '#') return 0;
    if (too_long) return fail(err, ps->line_no, "", "line too long");

    if (ps->in_net < 0) {
        if (strcmp(s, "network={") == 0) {
            int id = wpa_conf_add(c);
            if (id < 0) return fail(err, ps->line_no, "network", "too many networks");
            ps->in_net = id;
            ps->net_line = ps->line_no;
            return 0;
        }
        char *eq = strchr(s, '=');
        if (!eq) return fail(err, ps->line_no, "", "not a key=value line");
        *eq = '\0';
        char *key = trim(s), *val = trim(eq + 1);
        if (strcmp(key, "ctrl_interface") == 0) {
            if (strlen(val) >= WPA_CTRL_CAP) return fail(err, ps->line_no, key, "invalid value");
            memcpy(c->ctrl, val, strlen(val) + 1);
            c->has_ctrl = 1;
        } else if (strcmp(key, "update_config") == 0) {
            if (strcmp(val, "1") == 0) c->update_config = 1;
            else if (strcmp(val, "0") == 0) c->update_config = 0;
            else return fail(err, ps->line_no, key, "invalid value");
        } else {
            return fail(err, ps->line_no, key, "unsupported key");
        }
        return 0;
    }

    wpa_net_t *net = &c->net[ps->in_net];
    if (strcmp(s, "}") == 0) {
        if (!net->ssid[0]) return fail(err, ps->net_line, "ssid", "missing");
        if (!wpa_net_ready(net)) return fail(err, ps->net_line, "psk", "missing");
        net->persisted = 1;
        ps->in_net = -1;
        return 0;
    }
    char *eq = strchr(s, '=');
    if (!eq) return fail(err, ps->line_no, "", "not a key=value line");
    *eq = '\0';
    char *key = trim(s), *val = trim(eq + 1);
    if (strcmp(key, "ssid") != 0 && strcmp(key, "psk") != 0 && strcmp(key, "key_mgmt") != 0 &&
        strcmp(key, "priority") != 0 && strcmp(key, "scan_ssid") != 0 &&
        strcmp(key, "disabled") != 0)
        return fail(err, ps->line_no, key, "unsupported key");
    if (wpa_net_set(net, key, val) != 0) return fail(err, ps->line_no, key, "invalid value");
    return 0;
}

static int finish(parser_t *ps, wpa_conf_err_t *err)
{
    if (ps->in_net >= 0) return fail(err, ps->net_line, "network", "not closed");
    return 0;
}

int wpa_conf_parse(const char *text, wpa_conf_t *c, wpa_conf_err_t *err)
{
    wpa_conf_init(c);
    parser_t ps = { c, 0, -1, 0 };
    const char *p = text;
    char line[160];
    int rc = 0;

    while (*p && rc == 0) {
        size_t n = 0;
        int too_long = 0;
        while (*p && *p != '\n') {
            if (n + 1 < sizeof line) line[n++] = *p;
            else too_long = 1;
            p++;
        }
        if (*p == '\n') p++;
        line[n] = '\0';
        rc = feed_line(&ps, line, too_long, err);
    }
    if (rc == 0) rc = finish(&ps, err);
    wpa_conf_wipe(line, sizeof line);
    if (rc != 0) wpa_conf_init(c);
    return rc;
}

int wpa_conf_load(const char *path, wpa_conf_t *c, wpa_conf_err_t *err)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -ENOENT;

    wpa_conf_init(c);
    parser_t ps = { c, 0, -1, 0 };
    char line[160], chunk[96];
    size_t n = 0;
    int too_long = 0, rc = 0;
    ssize_t got;

    while (rc == 0 && (got = read(fd, chunk, sizeof chunk)) > 0) {
        for (ssize_t i = 0; i < got && rc == 0; i++) {
            if (chunk[i] != '\n') {
                if (n + 1 < sizeof line) line[n++] = chunk[i];
                else too_long = 1;
                continue;
            }
            line[n] = '\0';
            rc = feed_line(&ps, line, too_long, err);
            n = 0;
            too_long = 0;
        }
    }
    close(fd);
    if (rc == 0 && n > 0) {
        line[n] = '\0';
        rc = feed_line(&ps, line, too_long, err);
    }
    if (rc == 0) rc = finish(&ps, err);
    wpa_conf_wipe(line, sizeof line);
    wpa_conf_wipe(chunk, sizeof chunk);
    if (rc != 0) wpa_conf_init(c);
    return rc;
}

void wpa_conf_errmsg(const wpa_conf_err_t *err, char *out, size_t cap)
{
    if (err->key[0])
        snprintf(out, cap, "wpa_supplicant.conf: line %d: %s '%s'", err->line, err->why, err->key);
    else
        snprintf(out, cap, "wpa_supplicant.conf: line %d: %s", err->line, err->why);
}

/* ------------------------------------------------------------------ */
/* the list                                                            */
/* ------------------------------------------------------------------ */

int wpa_conf_count(const wpa_conf_t *c)
{
    int n = 0;
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++)
        if (c->net[i].used && c->net[i].ssid[0]) n++;
    return n;
}

int wpa_conf_add(wpa_conf_t *c)
{
    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        if (c->net[i].used) continue;
        memset(&c->net[i], 0, sizeof c->net[i]);
        c->net[i].used = 1;
        return i;
    }
    return -ENOSPC;
}

int wpa_conf_remove(wpa_conf_t *c, int id)
{
    if (id < 0 || id >= WPA_CONF_MAX_NETS || !c->net[id].used) return -ENOENT;
    wpa_conf_wipe(&c->net[id], sizeof c->net[id]);
    return 0;
}

wpa_net_t *wpa_conf_net(wpa_conf_t *c, int id)
{
    if (id < 0 || id >= WPA_CONF_MAX_NETS) return NULL;
    wpa_net_t *n = &c->net[id];
    return n->used && n->ssid[0] ? n : NULL;
}

/* ------------------------------------------------------------------ */
/* serialize                                                           */
/* ------------------------------------------------------------------ */

typedef int (*emit_fn)(void *ctx, const char *s, size_t n);

typedef struct {
    emit_fn fn;
    void   *ctx;
    int     err;
} out_t;

static void put(out_t *w, const char *fmt, const char *a)
{
    if (w->err) return;
    char t[96];
    int n = a ? snprintf(t, sizeof t, fmt, a) : snprintf(t, sizeof t, "%s", fmt);
    if (n < 0 || (size_t)n >= sizeof t) {
        w->err = -ENOSPC;
        return;
    }
    int rc = w->fn(w->ctx, t, (size_t)n);
    if (rc != 0) w->err = rc;
    wpa_conf_wipe(t, sizeof t);
}

static void put_int(out_t *w, const char *key, int v)
{
    char t[40];
    snprintf(t, sizeof t, "\t%s=%d\n", key, v);
    put(w, t, NULL);
}

static int emit(const wpa_conf_t *c, emit_fn fn, void *ctx)
{
    out_t w = { fn, ctx, 0 };

    if (c->has_ctrl) put(&w, "ctrl_interface=%s\n", c->ctrl);
    if (c->update_config) put(&w, "update_config=1\n", NULL);

    for (int i = 0; i < WPA_CONF_MAX_NETS; i++) {
        const wpa_net_t *n = &c->net[i];
        if (!n->used || !n->ssid[0] || n->temp || !wpa_net_ready(n)) continue;
        put(&w, "\nnetwork={\n", NULL);
        put(&w, "\tssid=\"%s\"\n", n->ssid);
        if (n->has_psk) {
            if (strlen(n->psk) == 64) put(&w, "\tpsk=%s\n", n->psk);
            else put(&w, "\tpsk=\"%s\"\n", n->psk);
        }
        const char *km = km_name(n->key_mgmt);
        if (km) put(&w, "\tkey_mgmt=%s\n", km);
        if (n->has_priority) put_int(&w, "priority", n->priority);
        if (n->scan_ssid) put_int(&w, "scan_ssid", 1);
        if (n->disabled) put_int(&w, "disabled", 1);
        put(&w, "}\n", NULL);
    }
    return w.err;
}

typedef struct {
    char  *buf;
    size_t cap;
    size_t o;
} mem_t;

static int emit_mem(void *ctx, const char *s, size_t n)
{
    mem_t *m = ctx;
    if (n >= m->cap - m->o) return -ENOSPC;
    memcpy(m->buf + m->o, s, n);
    m->o += n;
    m->buf[m->o] = '\0';
    return 0;
}

int wpa_conf_serialize(const wpa_conf_t *c, char *out, size_t cap)
{
    if (cap == 0) return -ENOSPC;
    out[0] = '\0';
    mem_t m = { out, cap, 0 };
    int rc = emit(c, emit_mem, &m);
    return rc ? rc : (int)m.o;
}

typedef struct {
    int    fd;
    char   buf[96];
    size_t n;
} file_t;

static int flush(file_t *f)
{
    if (f->n == 0) return 0;
    ssize_t w = write(f->fd, f->buf, f->n);
    int ok = w == (ssize_t)f->n;
    f->n = 0;
    return ok ? 0 : -EIO;
}

static int emit_file(void *ctx, const char *s, size_t n)
{
    file_t *f = ctx;
    if (n > sizeof f->buf) return -ENOSPC;
    if (f->n + n > sizeof f->buf) {
        int rc = flush(f);
        if (rc) return rc;
    }
    memcpy(f->buf + f->n, s, n);
    f->n += n;
    return 0;
}

int wpa_conf_save(const char *path, const wpa_conf_t *c)
{
    char tmp[64];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -ENAMETOOLONG;

    file_t f = { open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600), { 0 }, 0 };
    if (f.fd < 0) return -errno;
    int rc = emit(c, emit_file, &f);
    if (rc == 0) rc = flush(&f);
    if (close(f.fd) != 0 && rc == 0) rc = -EIO;
    wpa_conf_wipe(f.buf, sizeof f.buf);
    if (rc == 0 && rename(tmp, path) != 0) rc = -errno;
    if (rc != 0) unlink(tmp);
    return rc;
}
