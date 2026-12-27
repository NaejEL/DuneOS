#include "dnsmasq_conf.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/confline.h"
#include "duneos/errname.h"

#define METHOD_DHCP    1
#define METHOD_STATIC  2

static void say(const dm_env_t *env, const char *line)
{
    if (env->say) env->say(env->ctx, line);
}

static void say_refusal(const dm_env_t *env, const char *what, const char *key, int line)
{
    char msg[96];
    snprintf(msg, sizeof(msg), "dnsmasq: %s '%s' (line %d)", what, key, line);
    say(env, msg);
}

int dm_parse_ip(const char *s, uint32_t *out)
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

static uint32_t host_order(uint32_t a)
{
    return (a & 0xffu) << 24 | (a & 0xff00u) << 8 | (a >> 8 & 0xff00u) | a >> 24;
}

static void trim_end(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
}

static int parse_range(char *val, dm_conf_t *c)
{
    char *f[3];
    int n = 0;
    for (char *p = val;; ) {
        if (n == 3) return -EINVAL;
        f[n++] = p;
        char *comma = strchr(p, ',');
        if (!comma) break;
        *comma = '\0';
        p = comma + 1;
    }
    if (n < 2) return -EINVAL;
    uint32_t first, last, mask = 0;
    if (dm_parse_ip(f[0], &first) != 0 || dm_parse_ip(f[1], &last) != 0) return -EINVAL;
    if (host_order(first) > host_order(last)) return -EINVAL;
    if (n == 3 && dm_parse_ip(f[2], &mask) != 0) return -EINVAL;
    c->has_range = true;
    c->first = first;
    c->last = last;
    c->has_netmask = n == 3;
    c->netmask = mask;
    return 0;
}

static int parse_option(char *val, dm_conf_t *c)
{
    char *comma = strchr(val, ',');
    if (comma) *comma++ = '\0';
    if (strcmp(val, "3") != 0 && strcmp(val, "option:router") != 0) return -EINVAL;
    if (!comma) {
        c->router = false;
        c->router_addr_set = false;
        return 0;
    }
    uint32_t addr;
    if (dm_parse_ip(comma, &addr) != 0) return -EINVAL;
    c->router = true;
    c->router_addr_set = true;
    c->router_addr = addr;
    return 0;
}

int dm_parse(const char *text, dm_conf_t *c, const dm_env_t *env)
{
    memset(c, 0, sizeof(*c));
    c->router = true;

    bool seen_iface = false, seen_listen = false, seen_range = false, seen_opt = false, seen_port = false;
    int refused = 0, lineno = 0;
    char line[160];
    const char *p = text;
    int rc;
    while ((rc = conf_next_line(&p, line, sizeof(line))) != 0) {
        lineno++;
        char *s = (char *)conf_skip_space(line);
        if (*s == '\0' || *s == '#') continue;
        char *eq = strchr(s, '=');
        char *val = eq ? eq + 1 : NULL;
        if (eq) *eq = '\0';
        trim_end(s);
        if (val) trim_end(val);
        if (rc == -E2BIG) {
            say_refusal(env, "invalid value for", s, lineno);
            refused++;
            continue;
        }

        int bad = 0;
        if (!val) {
            say_refusal(env, "unsupported option", s, lineno);
            refused++;
            continue;
        }
        if (strcmp(s, "interface") == 0) {
            if (seen_iface || val[0] == '\0' || strlen(val) >= DM_IFNAME_MAX || strcmp(val, "lo") == 0) {
                bad = 1;
            } else {
                memcpy(c->iface, val, strlen(val) + 1);
                seen_iface = true;
            }
        } else if (strcmp(s, "listen-address") == 0) {
            bad = seen_listen || dm_parse_ip(val, &c->listen) != 0;
            if (!bad) c->has_listen = seen_listen = true;
        } else if (strcmp(s, "dhcp-range") == 0) {
            bad = seen_range || parse_range(val, c) != 0;
            seen_range = seen_range || !bad;
        } else if (strcmp(s, "dhcp-option") == 0) {
            bad = seen_opt || parse_option(val, c) != 0;
            seen_opt = seen_opt || !bad;
        } else if (strcmp(s, "port") == 0) {
            bad = seen_port || strcmp(val, "0") != 0;
            seen_port = true;
        } else {
            say_refusal(env, "unsupported option", s, lineno);
            refused++;
            continue;
        }
        if (bad) {
            say_refusal(env, "invalid value for", s, lineno);
            refused++;
        }
    }
    if (!seen_iface) {
        say(env, "dnsmasq: missing option 'interface'");
        refused++;
    }
    return refused;
}

void dm_init(dm_t *d, const char *path_arg)
{
    memset(d, 0, sizeof(*d));
    if (path_arg) snprintf(d->path, sizeof(d->path), "%s", path_arg);
    d->state = DM_WAITING;
}

static void set_error(dm_t *d, const dm_env_t *env, int err, const char *msg)
{
    d->state = DM_ERROR;
    d->err = err < 0 ? -err : err;
    if (msg) say(env, msg);
}

int dm_load(dm_t *d, const dm_env_t *env)
{
    char buf[DM_FILE_MAX + 1];
    const char *paths[3];
    int np = 0;
    if (d->path[0]) {
        paths[np++] = d->path;
    } else {
        paths[np++] = DM_PATH_DATA;
        paths[np++] = DM_PATH_ETC;
    }
    int n = -ENOENT;
    const char *used = paths[0];
    for (int i = 0; i < np; i++) {
        used = paths[i];
        n = env->read_file(env->ctx, used, buf, DM_FILE_MAX);
        if (n != -ENOENT) break;
    }
    if (n < 0) {
        char msg[96];
        if (n == -E2BIG) snprintf(msg, sizeof(msg), "dnsmasq: %s is larger than %d bytes", used, DM_FILE_MAX);
        else snprintf(msg, sizeof(msg), "dnsmasq: no configuration file");
        set_error(d, env, -n, msg);
        return n;
    }
    buf[n] = '\0';

    dm_conf_t fresh;
    if (dm_parse(buf, &fresh, env) != 0) {
        set_error(d, env, EINVAL, NULL);
        return -EINVAL;
    }
    d->conf = fresh;
    d->loaded = true;
    if (d->state == DM_ERROR) d->state = d->running ? DM_APPLIED : DM_WAITING;
    d->err = 0;
    return 0;
}

static void stop_server(dm_t *d, const dm_env_t *env)
{
    if (!d->running) return;
    env->dhcp_stop(env->ctx, d->conf.iface);
    d->running = false;
}

static bool subnet_has(uint32_t addr, uint32_t net, uint32_t mask)
{
    return (addr & mask) == (net & mask);
}

void dm_poll(dm_t *d, const dm_env_t *env)
{
    if (!d->loaded) return;
    const dm_conf_t *c = &d->conf;

    dm_iface_t info;
    int rc = env->iface(env->ctx, c->iface, &info);
    bool present = rc == 0;
    bool ours = present && env->configured(env->ctx, c->iface) > 0;

    if (d->running && ours && info.method == METHOD_STATIC && info.addr == d->run_addr &&
        info.mask == d->run_mask) {
        dm_publish(d, env, false);
        return;
    }
    if (d->running) stop_server(d, env);

    if (!present || (info.method == 0 && info.addr == 0)) {
        d->state = DM_WAITING;
        d->err = 0;
        dm_publish(d, env, false);
        return;
    }
    if (!ours || info.method != METHOD_STATIC) {
        char msg[96];
        snprintf(msg, sizeof(msg), "dnsmasq: %s needs an 'inet static' stanza in the interfaces file", c->iface);
        set_error(d, env, EADDRNOTAVAIL, msg);
        dm_publish(d, env, false);
        return;
    }
    if (info.addr == 0) {
        d->state = DM_WAITING;
        d->err = 0;
        dm_publish(d, env, false);
        return;
    }
    if (c->has_listen && c->listen != info.addr) {
        set_error(d, env, EADDRNOTAVAIL, "dnsmasq: listen-address is not an address of the interface");
        dm_publish(d, env, false);
        return;
    }
    if (!c->has_range || (c->has_netmask && c->netmask != info.mask) ||
        !subnet_has(c->first, info.addr, info.mask) || !subnet_has(c->last, info.addr, info.mask)) {
        set_error(d, env, EINVAL, "dnsmasq: dhcp-range is not inside the interface's subnet");
        dm_publish(d, env, false);
        return;
    }
    if (c->router_addr_set && c->router_addr != info.addr) {
        set_error(d, env, EINVAL, "dnsmasq: dhcp-option router must be the interface's own address");
        dm_publish(d, env, false);
        return;
    }
    rc = env->dhcp_start(env->ctx, c->iface, c->first, c->last, c->router);
    if (rc < 0) {
        set_error(d, env, -rc, "dnsmasq: the DHCP server did not start");
        dm_publish(d, env, false);
        return;
    }
    d->running = true;
    d->run_addr = info.addr;
    d->run_mask = info.mask;
    d->state = DM_APPLIED;
    d->err = 0;
    dm_publish(d, env, false);
}

void dm_reload(dm_t *d, const dm_env_t *env)
{
    dm_conf_t before = d->conf;
    bool had = d->loaded;
    if (dm_load(d, env) != 0) {
        dm_publish(d, env, false);
        return;
    }
    if (had && memcmp(&before, &d->conf, sizeof(before)) != 0) {
        env->dhcp_stop(env->ctx, before.iface);
        d->running = false;
    }
    dm_poll(d, env);
}

void dm_turn(dm_t *d, const dm_env_t *env, const char *request)
{
    if (request && strcmp(request, "RELOAD") == 0) {
        dm_reload(d, env);
        return;
    }
    dm_poll(d, env);
    if (request && strcmp(request, "STATUS") == 0) dm_publish(d, env, true);
}

static void dotted(uint32_t a, char *out, size_t n)
{
    snprintf(out, n, "%u.%u.%u.%u", (unsigned)(a & 0xff), (unsigned)(a >> 8 & 0xff),
             (unsigned)(a >> 16 & 0xff), (unsigned)(a >> 24));
}

void dm_publish(dm_t *d, const dm_env_t *env, bool force)
{
    static const char *const names[] = { "waiting", "applied", "error" };
    char addr[16] = "", first[16] = "", last[16] = "", text[256];
    if (d->loaded) {
        dotted(d->run_addr, addr, sizeof(addr));
        if (!d->running) addr[0] = '\0';
        if (d->conf.has_range) {
            dotted(d->conf.first, first, sizeof(first));
            dotted(d->conf.last, last, sizeof(last));
        }
    }
    int n = snprintf(text, sizeof(text),
                     "interface=%s\naddress=%s\nrange=%s%s%s\nrouter=%s\nstate=%s\nerror=%s\n",
                     d->loaded ? d->conf.iface : "", addr, first, first[0] ? "-" : "", last,
                     d->loaded && d->conf.router ? "yes" : "no", names[d->state],
                     d->state == DM_ERROR ? net_errname(d->err) : "none");
    if (n < 0 || (size_t)n >= sizeof(text)) return;
    if (!force && (size_t)n == d->last_len && memcmp(text, d->last, (size_t)n) == 0) return;
    memcpy(d->last, text, (size_t)n);
    d->last_len = (size_t)n;
    env->publish(env->ctx, text, (size_t)n);
}

int dm_check(dm_t *d, const dm_env_t *env)
{
    if (dm_load(d, env) != 0) return 1;
    say(env, "dnsmasq: syntax check OK.");
    return 0;
}
