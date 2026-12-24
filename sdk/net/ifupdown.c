#include "duneos/ifupdown.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/confline.h"
#include "duneos/errname.h"

#define LINE_MAX_BYTES 160
#define WORD_MAX       64

static uint32_t swap32(uint32_t v)
{
    return (v >> 24) | ((v >> 8) & 0xff00u) | ((v << 8) & 0xff0000u) | (v << 24);
}

static void ip_str(uint32_t a, char out[16])
{
    snprintf(out, 16, "%u.%u.%u.%u", (unsigned)(a & 0xff), (unsigned)((a >> 8) & 0xff),
             (unsigned)((a >> 16) & 0xff), (unsigned)(a >> 24));
}

uint32_t ifu_prefix_mask(int prefix)
{
    if (prefix <= 0) return 0;
    if (prefix >= 32) return 0xffffffffu;
    return swap32(~(0xffffffffu >> prefix));
}

static bool mask_valid(uint32_t mask)
{
    uint32_t inv = ~swap32(mask);
    return (inv & (inv + 1u)) == 0;
}

int ifu_parse_ip(const char *s, uint32_t *out)
{
    uint32_t addr = 0;
    const char *p = s;
    for (int octet = 0; octet < 4; octet++) {
        if (*p < '0' || *p > '9') return -EINVAL;
        unsigned v = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (unsigned)(*p++ - '0');
            if (++digits > 3 || v > 255) return -EINVAL;
        }
        addr |= (uint32_t)v << (8 * octet);
        if (octet < 3 && *p++ != '.') return -EINVAL;
    }
    if (*p != '\0') return -EINVAL;
    *out = addr;
    return 0;
}

static int parse_uint(const char *s, uint32_t max, uint32_t *out)
{
    if (*s == '\0') return -EINVAL;
    uint64_t v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return -EINVAL;
        v = v * 10 + (uint64_t)(*s - '0');
        if (v > max) return -EINVAL;
    }
    *out = (uint32_t)v;
    return 0;
}

/* ---- parser --------------------------------------------------------------- */

typedef struct {
    ifu_config_t     *cfg;
    const ifu_io_t   *io;
    bool              bad[IFU_MAX_IFACES];
    int               refused;
} pstate_t;

static void report(pstate_t *ps, const char *what, const char *word, int line)
{
    char msg[160];
    snprintf(msg, sizeof(msg), "%s: %s '%s' (line %d)", ps->io->prog, what, word, line);
    ps->io->say(ps->io->ctx, msg);
    ps->refused++;
}

static void unsupported(pstate_t *ps, const char *word, int line)
{
    report(ps, "unsupported option", word, line);
}

static void invalid(pstate_t *ps, const char *word, int line)
{
    report(ps, "invalid value for", word, line);
}

static const char *take_word(const char *p, char *out, size_t cap)
{
    p = conf_skip_space(p);
    size_t n = 0;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        if (n + 1 < cap) out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    return p;
}

static int slot_of(pstate_t *ps, const char *name)
{
    ifu_config_t *cfg = ps->cfg;
    for (int i = 0; i < cfg->count; i++) {
        if (strcmp(cfg->iface[i].name, name) == 0) return i;
    }
    if (cfg->count >= IFU_MAX_IFACES || strlen(name) >= IFU_NAME_MAX) return -1;
    ifu_iface_t *f = &cfg->iface[cfg->count];
    memset(f, 0, sizeof(*f));
    memcpy(f->name, name, strlen(name) + 1);
    f->prefix = -1;
    ps->bad[cfg->count] = false;
    return cfg->count++;
}

static bool is_stanza_word(const char *w)
{
    return strcmp(w, "auto") == 0 || strcmp(w, "allow-hotplug") == 0 || strcmp(w, "iface") == 0 ||
           strcmp(w, "source") == 0 || strcmp(w, "mapping") == 0 || strcmp(w, "source-directory") == 0 ||
           strncmp(w, "allow-", 6) == 0;
}

static void option(pstate_t *ps, int cur, const char *word, const char *val, int line)
{
    ifu_iface_t *f = &ps->cfg->iface[cur];
    bool is_static = f->method == IFU_STATIC;
    bool routed = is_static || f->method == IFU_DHCP;
    uint32_t v;

    if (strcmp(word, "address") == 0 && is_static) {
        char ip[WORD_MAX];
        const char *slash = strchr(val, '/');
        size_t n = slash ? (size_t)(slash - val) : strlen(val);
        if (n == 0 || n >= sizeof(ip)) goto bad_value;
        memcpy(ip, val, n);
        ip[n] = '\0';
        if (ifu_parse_ip(ip, &v) != 0) goto bad_value;
        f->prefix = -1;
        if (slash) {
            uint32_t pl;
            if (parse_uint(slash + 1, 32, &pl) != 0) goto bad_value;
            f->prefix = (int)pl;
        }
        f->has_addr = true;
        f->addr = v;
        f->line_addr = line;
    } else if (strcmp(word, "netmask") == 0 && is_static) {
        if (ifu_parse_ip(val, &v) != 0 || !mask_valid(v)) goto bad_value;
        f->has_netmask = true;
        f->netmask = v;
        f->line_netmask = line;
    } else if (strcmp(word, "gateway") == 0 && routed) {
        if (ifu_parse_ip(val, &v) != 0 || v == 0) goto bad_value;
        f->has_gw = true;
        f->gw = v;
    } else if (strcmp(word, "metric") == 0 && routed) {
        if (parse_uint(val, 0x7fffffffu, &v) != 0) goto bad_value;
        f->has_metric = true;
        f->metric = v;
    } else {
        unsupported(ps, word, line);
        ps->bad[cur] = true;
    }
    return;

bad_value:
    invalid(ps, word, line);
    ps->bad[cur] = true;
}

static void parse_text(pstate_t *ps, const char *text, int depth)
{
    char line[LINE_MAX_BYTES];
    int cur = -1;
    bool skip = false;
    int lineno = 0;
    int rc;

    while ((rc = conf_next_line(&text, line, sizeof(line))) != 0) {
        lineno++;
        const char *p = conf_skip_space(line);
        if (*p == '\0' || *p == '#') continue;
        if (rc < 0) {
            invalid(ps, "line", lineno);
            continue;
        }

        char word[WORD_MAX];
        p = take_word(p, word, sizeof(word));

        if (!is_stanza_word(word)) {
            if (skip) continue;
            if (cur < 0) {
                unsupported(ps, word, lineno);
                continue;
            }
            if (strcmp(word, "address") != 0 && strcmp(word, "netmask") != 0 &&
                strcmp(word, "gateway") != 0 && strcmp(word, "metric") != 0) {
                unsupported(ps, word, lineno);
                ps->bad[cur] = true;
                continue;
            }
            char val[WORD_MAX];
            const char *rest = take_word(p, val, sizeof(val));
            char extra[WORD_MAX];
            take_word(rest, extra, sizeof(extra));
            if (val[0] == '\0' || extra[0] != '\0') {
                invalid(ps, word, lineno);
                ps->bad[cur] = true;
                continue;
            }
            option(ps, cur, word, val, lineno);
            continue;
        }

        cur = -1;
        skip = false;

        if (strcmp(word, "auto") == 0 || strcmp(word, "allow-hotplug") == 0) {
            bool hot = strcmp(word, "allow-hotplug") == 0;
            char name[WORD_MAX];
            for (;;) {
                p = take_word(p, name, sizeof(name));
                if (name[0] == '\0') break;
                int i = slot_of(ps, name);
                if (i < 0) {
                    invalid(ps, name, lineno);
                    continue;
                }
                if (hot) ps->cfg->iface[i].hotplug = true;
                else ps->cfg->iface[i].autoup = true;
            }
        } else if (strcmp(word, "iface") == 0) {
            char name[WORD_MAX], family[WORD_MAX], method[WORD_MAX];
            p = take_word(p, name, sizeof(name));
            p = take_word(p, family, sizeof(family));
            p = take_word(p, method, sizeof(method));
            if (!name[0] || !family[0] || !method[0]) {
                invalid(ps, "iface", lineno);
                skip = true;
                continue;
            }
            ifu_method_t m;
            if (strcmp(family, "inet") != 0) {
                unsupported(ps, family, lineno);
                skip = true;
                continue;
            }
            if (strcmp(method, "static") == 0) m = IFU_STATIC;
            else if (strcmp(method, "dhcp") == 0) m = IFU_DHCP;
            else if (strcmp(method, "manual") == 0) m = IFU_MANUAL;
            else if (strcmp(method, "loopback") == 0) m = IFU_LOOPBACK;
            else {
                unsupported(ps, method, lineno);
                skip = true;
                continue;
            }
            int i = slot_of(ps, name);
            if (i < 0 || ps->cfg->iface[i].declared) {
                invalid(ps, "iface", lineno);
                skip = true;
                continue;
            }
            ifu_iface_t *f = &ps->cfg->iface[i];
            f->declared = true;
            f->method = m;
            f->line = lineno;
            cur = i;
        } else if (strcmp(word, "source") == 0) {
            char path[WORD_MAX];
            take_word(p, path, sizeof(path));
            if (path[0] == '\0' || depth > 0 || strpbrk(path, "*?[") != NULL) {
                unsupported(ps, "source", lineno);
                continue;
            }
            char sub[IFU_FILE_MAX + 1];
            int n = ps->io->read(ps->io->ctx, path, sub, sizeof(sub));
            if (n < 0 || n >= IFU_FILE_MAX) {
                invalid(ps, "source", lineno);
                continue;
            }
            sub[n] = '\0';
            parse_text(ps, sub, depth + 1);
        } else {
            unsupported(ps, word, lineno);
            skip = true;
        }
    }
}

int ifu_parse(const char *text, ifu_config_t *cfg, const ifu_io_t *io)
{
    memset(cfg, 0, sizeof(*cfg));
    pstate_t ps = { .cfg = cfg, .io = io };
    parse_text(&ps, text, 0);

    int out = 0;
    for (int i = 0; i < cfg->count; i++) {
        ifu_iface_t *f = &cfg->iface[i];
        if (!f->declared || ps.bad[i]) continue;
        if (f->has_addr && f->prefix >= 0 && f->has_netmask && ifu_prefix_mask(f->prefix) != f->netmask) {
            invalid(&ps, "netmask", f->line_netmask);
            continue;
        }
        f->mask = f->prefix >= 0 ? ifu_prefix_mask(f->prefix)
                  : f->has_netmask ? f->netmask
                                   : ifu_prefix_mask(24);
        if (out != i) cfg->iface[out] = *f;
        out++;
    }
    cfg->count = out;
    return ps.refused;
}

int ifu_load(const char *path_arg, ifu_config_t *cfg, const ifu_io_t *io, int *refused)
{
    char buf[IFU_FILE_MAX + 1];
    int n;
    if (path_arg) {
        n = io->read(io->ctx, path_arg, buf, sizeof(buf));
    } else {
        n = io->read(io->ctx, IFU_DATA_PATH, buf, sizeof(buf));
        if (n == -ENOENT) n = io->read(io->ctx, IFU_ETC_PATH, buf, sizeof(buf));
    }
    if (n < 0) return n;
    if (n >= IFU_FILE_MAX) return -E2BIG;
    buf[n] = '\0';
    int r = ifu_parse(buf, cfg, io);
    if (refused) *refused = r;
    return 0;
}

const ifu_iface_t *ifu_find(const ifu_config_t *cfg, const char *name)
{
    for (int i = 0; i < cfg->count; i++) {
        if (strcmp(cfg->iface[i].name, name) == 0) return &cfg->iface[i];
    }
    return NULL;
}

bool ifu_same(const ifu_iface_t *a, const ifu_iface_t *b)
{
    return strcmp(a->name, b->name) == 0 && a->method == b->method && a->has_addr == b->has_addr &&
           a->addr == b->addr && a->mask == b->mask && a->has_gw == b->has_gw && a->gw == b->gw &&
           a->has_metric == b->has_metric && a->metric == b->metric;
}

/* ---- apply ---------------------------------------------------------------- */

#define STATE_MAX 512

static bool state_line_matches(const char *line, const char *name)
{
    size_t n = strlen(name);
    return strncmp(line, name, n) == 0 && line[n] == '=' && strncmp(line + n + 1, name, n) == 0 &&
           line[2 * n + 1] == '\0';
}

static int state_load(const ifu_ops_t *ops, char *buf)
{
    int n = ops->state_read(ops->ctx, buf, STATE_MAX);
    if (n < 0) n = 0;
    if (n >= STATE_MAX) n = STATE_MAX - 1;
    buf[n] = '\0';
    return n;
}

bool ifu_state_has(const ifu_ops_t *ops, const char *name)
{
    char buf[STATE_MAX];
    state_load(ops, buf);
    const char *text = buf;
    char line[IFU_NAME_MAX * 2 + 4];
    while (conf_next_line(&text, line, sizeof(line)) != 0) {
        if (state_line_matches(line, name)) return true;
    }
    return false;
}

static int state_rewrite(const ifu_ops_t *ops, const char *name, bool add)
{
    char buf[STATE_MAX];
    char out[STATE_MAX];
    state_load(ops, buf);
    size_t len = 0;
    const char *text = buf;
    char line[IFU_NAME_MAX * 2 + 4];
    int rc;
    while ((rc = conf_next_line(&text, line, sizeof(line))) != 0) {
        if (rc < 0 || line[0] == '\0' || state_line_matches(line, name)) continue;
        size_t l = strlen(line);
        if (len + l + 1 >= sizeof(out)) return -E2BIG;
        memcpy(out + len, line, l);
        len += l;
        out[len++] = '\n';
    }
    if (add) {
        int w = snprintf(out + len, sizeof(out) - len, "%s=%s\n", name, name);
        if (w < 0 || (size_t)w >= sizeof(out) - len) return -E2BIG;
        len += (size_t)w;
    }
    return ops->state_write(ops->ctx, out, len);
}

static int failed(const ifu_ops_t *ops, const ifu_opts_t *o, const char *name, const char *what, int rc)
{
    char msg[120];
    snprintf(msg, sizeof(msg), "%s: %s: %s failed: %s", o->prog, name, what, net_errtext(-rc));
    ops->say(ops->ctx, msg);
    return 1;
}

static void say_f(const ifu_ops_t *ops, const char *fmt, const char *prog, const char *name)
{
    char msg[96];
    snprintf(msg, sizeof(msg), fmt, prog, name);
    ops->say(ops->ctx, msg);
}

static bool announce(const ifu_ops_t *ops, const ifu_opts_t *o, const char *fmt, const char *arg)
{
    if (o->dry || o->verbose) {
        char msg[96];
        snprintf(msg, sizeof(msg), fmt, arg);
        ops->out(ops->ctx, msg);
    }
    return !o->dry;
}

static int flags_ignorable(int rc)
{
    return rc == -EOPNOTSUPP || rc == -ENOTTY;
}

int ifu_up(const ifu_iface_t *f, const ifu_ops_t *ops, const ifu_opts_t *o)
{
    if (f->method == IFU_LOOPBACK) return 0;
    if (!o->dry && !ops->exists(ops->ctx, f->name)) {
        say_f(ops, "%s: interface %s not found", o->prog, f->name);
        return 1;
    }
    if (!o->force && ifu_state_has(ops, f->name)) {
        say_f(ops, "%s: interface %s already configured", o->prog, f->name);
        return 0;
    }
    if (f->method == IFU_STATIC && !f->has_addr) {
        say_f(ops, "%s: interface %s has no address", o->prog, f->name);
        return 1;
    }

    char a[16], b[16];
    const char *n = f->name;
    int rc;

    if (announce(ops, o, "set up", "")) {
        rc = ops->set_flags(ops->ctx, n, true);
        if (rc < 0 && !flags_ignorable(rc)) return failed(ops, o, n, "set up", rc);
    }

    if (f->method == IFU_STATIC) {
        if (announce(ops, o, "stop dhcp server%s", "")) ops->dhcp_stop(ops->ctx, n);
        ip_str(f->addr, a);
        if (announce(ops, o, "set address %s", a)) {
            rc = ops->set_addr(ops->ctx, n, f->addr);
            if (rc < 0) return failed(ops, o, n, "set address", rc);
        }
        ip_str(f->mask, a);
        if (announce(ops, o, "set netmask %s", a)) {
            rc = ops->set_netmask(ops->ctx, n, f->mask);
            if (rc < 0) return failed(ops, o, n, "set netmask", rc);
        }
        if (announce(ops, o, "set method static%s", "")) {
            rc = ops->set_method_static(ops->ctx, n);
            if (rc < 0) return failed(ops, o, n, "set method", rc);
        }
    } else if (f->method == IFU_DHCP) {
        if (announce(ops, o, "set method dhcp%s", "")) {
            rc = ops->set_method_dhcp(ops->ctx, n);
            if (rc < 0) return failed(ops, o, n, "set method", rc);
        }
    }

    if (f->method != IFU_MANUAL) {
        if (f->has_metric) {
            snprintf(b, sizeof(b), "%u", (unsigned)f->metric);
            if (announce(ops, o, "set metric %s", b)) {
                rc = ops->set_metric(ops->ctx, n, f->metric);
                if (rc < 0) return failed(ops, o, n, "set metric", rc);
            }
        }
        if (f->has_gw) {
            ip_str(f->gw, a);
            if (announce(ops, o, "add default gateway %s", a)) {
                rc = ops->add_gateway(ops->ctx, n, f->gw);
                if (rc < 0) {
                    failed(ops, o, n, "add gateway", rc);
                    if (f->method == IFU_STATIC) return 1;
                }
            }
        }
    }

    if (!o->dry) {
        rc = state_rewrite(ops, n, true);
        if (rc < 0) return failed(ops, o, n, "state write", rc);
    }
    return 0;
}

int ifu_down(const ifu_iface_t *f, const ifu_ops_t *ops, const ifu_opts_t *o)
{
    if (f->method == IFU_LOOPBACK) return 0;
    if (!o->dry && !ops->exists(ops->ctx, f->name)) {
        say_f(ops, "%s: interface %s not found", o->prog, f->name);
        return 1;
    }
    if (!o->force && !ifu_state_has(ops, f->name)) {
        say_f(ops, "%s: interface %s not configured", o->prog, f->name);
        return 0;
    }

    int rc;
    if (f->method == IFU_STATIC && announce(ops, o, "stop dhcp server%s", "")) ops->dhcp_stop(ops->ctx, f->name);
    if (announce(ops, o, "set down%s", "")) {
        rc = ops->set_flags(ops->ctx, f->name, false);
        if (rc < 0 && !flags_ignorable(rc)) return failed(ops, o, f->name, "set down", rc);
    }
    if (!o->dry) {
        rc = state_rewrite(ops, f->name, false);
        if (rc < 0) return failed(ops, o, f->name, "state write", rc);
    }
    return 0;
}

/* ---- ifup / ifdown command ------------------------------------------------ */

static int usage(const ifu_io_t *io)
{
    char msg[96];
    snprintf(msg, sizeof(msg), "usage: %s [-a] [-n] [-v] [-f] [-i <file>] [<interface>...]", io->prog);
    io->say(io->ctx, msg);
    return 1;
}

int ifu_cli(bool down, int argc, char **argv, const ifu_io_t *io, const ifu_ops_t *ops)
{
    ifu_opts_t o = { .prog = io->prog };
    bool all = false;
    const char *file = NULL;
    const char *names[IFU_MAX_IFACES];
    int nnames = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (a[0] != '-' || a[1] == '\0') {
            if (nnames >= IFU_MAX_IFACES) return usage(io);
            names[nnames++] = a;
            continue;
        }
        for (const char *c = a + 1; *c; c++) {
            if (*c == 'a') all = true;
            else if (*c == 'n') o.dry = true;
            else if (*c == 'v') o.verbose = true;
            else if (*c == 'f') o.force = true;
            else if (*c == 'i' && c[1] == '\0' && i + 1 < argc) file = argv[++i];
            else {
                char msg[96];
                snprintf(msg, sizeof(msg), *c == 'i' ? "%s: option requires an argument -- '%c'"
                                                     : "%s: invalid option -- '%c'", io->prog, *c);
                io->say(io->ctx, msg);
                return usage(io);
            }
        }
    }
    if (!all && nnames == 0) return usage(io);

    ifu_config_t cfg;
    int refused = 0;
    int rc = ifu_load(file, &cfg, io, &refused);
    if (rc < 0) {
        char msg[96];
        snprintf(msg, sizeof(msg), "%s: cannot read the interfaces file: %s", io->prog, net_errtext(-rc));
        io->say(io->ctx, msg);
        return 1;
    }

    int status = refused > 0 ? 1 : 0;
    if (all) {
        for (int k = 0; k < cfg.count; k++) {
            const ifu_iface_t *f = &cfg.iface[down ? cfg.count - 1 - k : k];
            if (!f->autoup) continue;
            if ((down ? ifu_down(f, ops, &o) : ifu_up(f, ops, &o)) != 0) status = 1;
        }
    }
    for (int k = 0; k < nnames; k++) {
        const ifu_iface_t *f = ifu_find(&cfg, names[k]);
        if (!f) {
            char msg[96];
            snprintf(msg, sizeof(msg), "%s: unknown interface %s", io->prog, names[k]);
            io->say(io->ctx, msg);
            status = 1;
            continue;
        }
        if ((down ? ifu_down(f, ops, &o) : ifu_up(f, ops, &o)) != 0) status = 1;
    }
    return status;
}

/* ---- networking service --------------------------------------------------- */

static bool wants_apply(const ifu_iface_t *f)
{
    return f->method != IFU_LOOPBACK && (f->autoup || f->hotplug);
}

void ifu_net_init(ifu_net_t *n, const ifu_config_t *cfg)
{
    memset(n, 0, sizeof(*n));
    n->cfg = *cfg;
    for (int i = 0; i < cfg->count; i++) n->pending[i] = wants_apply(&cfg->iface[i]);
}

int ifu_net_poll(ifu_net_t *n, int64_t now_ms, const ifu_ops_t *ops, const ifu_opts_t *o)
{
    if (n->polled && now_ms - n->last_ms < IFU_NET_POLL_MS) goto count;
    n->polled = true;
    n->last_ms = now_ms;
    for (int i = 0; i < n->cfg.count; i++) {
        if (!n->pending[i] || !ops->exists(ops->ctx, n->cfg.iface[i].name)) continue;
        ifu_opts_t one = *o;
        one.force = o->force || n->force[i];
        ifu_up(&n->cfg.iface[i], ops, &one);
        n->pending[i] = false;
        n->force[i] = false;
    }
count:;
    int left = 0;
    for (int i = 0; i < n->cfg.count; i++) left += n->pending[i] ? 1 : 0;
    return left;
}

void ifu_net_reload(ifu_net_t *n, const ifu_config_t *cfg)
{
    ifu_net_t next;
    ifu_net_init(&next, cfg);
    next.last_ms = n->last_ms;
    next.polled = n->polled;
    for (int i = 0; i < cfg->count; i++) {
        const ifu_iface_t *old = ifu_find(&n->cfg, cfg->iface[i].name);
        if (!old) continue;
        int oi = (int)(old - n->cfg.iface);
        if (ifu_same(old, &cfg->iface[i])) {
            next.pending[i] = wants_apply(&cfg->iface[i]) &&
                              (n->pending[oi] || !wants_apply(old));
            next.force[i] = n->force[oi];
        } else {
            next.force[i] = true;
        }
    }
    *n = next;
}
