#include "duneos/net_exclusive.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

const char *netx_daemon_name(netx_role_t role)
{
    return role == NETX_ACCESS_POINT ? "hostapd" : "wpa_supplicant";
}

bool netx_info_has_psram(const char *info)
{
    if (!info) return false;
    for (const char *p = info; (p = strstr(p, "psram:")) != NULL; p += 6)
        if (p == info || p[-1] == '\n') return atoi(p + 6) > 0;
    return false;
}

static int wait_gone(const netx_ops_t *ops, const char *name)
{
    for (unsigned waited = 0; ops->running(name, ops->ctx); waited += NETX_POLL_MS) {
        if (waited >= NETX_STOP_WAIT_MS) return -ETIMEDOUT;
        ops->wait_ms(NETX_POLL_MS, ops->ctx);
    }
    return 0;
}

static int stop_and_wait(const netx_ops_t *ops, const char *name)
{
    int rc = ops->stop(name, ops->ctx);
    if (rc != 0 && rc != -ENOENT) {
        ops->say(rc == -EAGAIN ? "It is still starting, try again" : "Cannot stop it", ops->ctx);
        return rc;
    }
    rc = wait_gone(ops, name);
    if (rc != 0) ops->say("It does not stop; nothing started", ops->ctx);
    return rc;
}

bool netx_would_stop(const netx_ops_t *ops, netx_role_t role)
{
    if (ops->has_psram(ops->ctx)) return false;
    const netx_role_t other = role == NETX_STATION ? NETX_ACCESS_POINT : NETX_STATION;
    return ops->running(netx_daemon_name(other), ops->ctx);
}

int netx_make_room(const netx_ops_t *ops, netx_role_t role)
{
    if (ops->has_psram(ops->ctx)) return 0;
    const netx_role_t other = role == NETX_STATION ? NETX_ACCESS_POINT : NETX_STATION;
    const char *name = netx_daemon_name(other);
    if (!ops->running(name, ops->ctx)) return 0;

    ops->say(other == NETX_ACCESS_POINT ? "Stops the access point" : "Stops the Wi-Fi link",
             ops->ctx);
    return stop_and_wait(ops, name);
}

int netx_start(const netx_ops_t *ops, netx_role_t role)
{
    int rc = netx_make_room(ops, role);
    if (rc != 0) return rc;
    return ops->launch(netx_daemon_name(role), ops->ctx);
}

int netx_release_access_point(const netx_ops_t *ops)
{
    if (ops->has_psram(ops->ctx)) return 0;
    const char *name = netx_daemon_name(NETX_ACCESS_POINT);
    if (!ops->running(name, ops->ctx)) return 0;
    return stop_and_wait(ops, name);
}
