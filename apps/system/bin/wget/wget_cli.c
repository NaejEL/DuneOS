#include "wget_cli.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/errname.h"

int wg_parse(int argc, char **argv, wg_opts_t *o)
{
    memset(o, 0, sizeof(*o));
    o->timeout_s = WG_DEFAULT_TIMEOUT_S;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-q") == 0) {
            o->quiet = true;
        } else if (strcmp(a, "-O") == 0) {
            if (++i >= argc) return -EINVAL;
            o->out = argv[i];
        } else if (strcmp(a, "-T") == 0) {
            if (++i >= argc) return -EINVAL;
            int v = 0;
            const char *s = argv[i];
            if (*s == '\0') return -EINVAL;
            for (; *s; s++) {
                if (*s < '0' || *s > '9' || v > 3600) return -EINVAL;
                v = v * 10 + (*s - '0');
            }
            if (v < 1 || v > 3600) return -EINVAL;
            o->timeout_s = v;
        } else if (a[0] == '-' && a[1] != '\0') {
            if (!strchr("qOT", a[1])) o->bad = a[1];
            return -EINVAL;
        } else if (!o->url) {
            o->url = a;
        } else {
            return -EINVAL;
        }
    }
    return o->url ? 0 : -EINVAL;
}

void wg_default_name(const char *url, char *out, size_t cap)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char *path = strchr(p, '/');
    if (!path) {
        snprintf(out, cap, "index.html");
        return;
    }
    size_t end = strcspn(path, "?#");
    const char *last = path;
    for (size_t i = 0; i < end; i++) {
        if (path[i] == '/') last = path + i + 1;
    }
    size_t n = (size_t)(path + end - last);
    if (n == 0 || n >= cap) {
        snprintf(out, cap, "index.html");
        return;
    }
    memcpy(out, last, n);
    out[n] = '\0';
}

static bool connect_failure(int rc)
{
    return rc == -ECONNREFUSED || rc == -EHOSTUNREACH || rc == -ENETUNREACH ||
           rc == -ENETDOWN || rc == -EADDRNOTAVAIL;
}

void wg_host(const char *url, char *out, size_t cap)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    size_t n = strcspn(p, ":/?#");
    if (n >= cap) n = cap - 1;
    memcpy(out, p, n);
    out[n] = '\0';
}

int wg_exit(int rc, int status, const char *host, char *msg, size_t cap)
{
    msg[0] = '\0';
    if (rc == 0 && status >= 200 && status < 300) return 0;
    if (rc == 0) {
        snprintf(msg, cap, "wget: server returned error: %d", status);
    } else if (rc == -ETIMEDOUT) {
        snprintf(msg, cap, "wget: download timed out");
    } else if (connect_failure(rc)) {
        snprintf(msg, cap, "wget: can't connect to remote host (%s): %s", host, net_errtext(rc));
    } else if (rc == -ENOTSUP) {
        snprintf(msg, cap, "wget: only http:// is supported");
    } else if (rc == -EINVAL) {
        snprintf(msg, cap, "wget: bad URL");
    } else {
        snprintf(msg, cap, "wget: %s", net_errtext(rc));
    }
    return 1;
}

typedef struct {
    const wg_env_t *env;
    const char     *path;
    int             fd;
    bool            to_stdout;
    int             err;
} sink_t;

static int sink(const void *data, size_t len, void *ctx)
{
    sink_t *s = ctx;
    if (s->to_stdout) {
        s->env->out(s->env->ctx, data, len);
        return 0;
    }
    if (s->fd < 0) {
        int fd = s->env->open_out(s->env->ctx, s->path);
        if (fd < 0) {
            s->err = fd;
            return fd;
        }
        s->fd = fd;
    }
    int rc = s->env->write_out(s->env->ctx, s->fd, data, len);
    if (rc < 0) s->err = rc;
    return rc < 0 ? rc : 0;
}

int wg_run(const wg_opts_t *o, const wg_env_t *env)
{
    char name[WG_NAME_MAX];
    const char *path = o->out;
    if (!path) {
        wg_default_name(o->url, name, sizeof(name));
        path = name;
    }
    sink_t s = { .env = env, .path = path, .fd = -1, .to_stdout = strcmp(path, "-") == 0 };

    int status = 0;
    int rc = env->get(env->ctx, o->url, o->timeout_s * 1000, sink, &s, &status);
    if (s.err < 0) rc = s.err;
    if (s.fd >= 0) env->close_out(env->ctx, s.fd);

    char host[WG_HOST_MAX];
    wg_host(o->url, host, sizeof(host));
    char msg[WG_MSG_MAX];
    int code = wg_exit(rc, status, host, msg, sizeof(msg));
    if (code != 0) {
        if (s.fd >= 0) env->remove_out(env->ctx, path);
        env->err(env->ctx, msg);
    } else if (!o->quiet && !s.to_stdout) {
        char line[WG_NAME_MAX + 16];
        snprintf(line, sizeof(line), "saved to %s", path);
        env->err(env->ctx, line);
    }
    return code;
}
