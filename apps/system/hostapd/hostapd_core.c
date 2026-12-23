#include "hostapd_core.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "duneos/confline.h"
#include "duneos/logfmt.h"

#define BUILTIN_ADDR     0x0104A8C0u   /* 192.168.4.1, network order on a little-endian CPU */
#define STATUS_EVERY_MS  1000u

static const uint32_t s_retry_s[HOSTAPD_RETRY_STEPS] = { 5, 10, 20, 40, 60 };

static void say(hostapd_t *h, const char *line)
{
    if (h->env->log) h->env->log(h->env->ctx, line);
}

static void set_detail(hostapd_t *h, const char *text)
{
    snprintf(h->detail, sizeof(h->detail), "%s", text);
}

static void publish(hostapd_t *h)
{
    hostapd_state_t st;
    memset(&st, 0, sizeof(st));
    st.enabled = h->up;
    st.err = h->err;
    snprintf(st.detail, sizeof(st.detail), "%s", h->detail);
    snprintf(st.ssid, sizeof(st.ssid), "%s", h->cfg.ssid);
    st.channel = h->cfg.channel;
    st.wpa = h->cfg.wpa;
    snprintf(st.key_mgmt, sizeof(st.key_mgmt), "%s", h->cfg.key_mgmt);
    snprintf(st.pairwise, sizeof(st.pairwise), "%s", h->cfg.pairwise);
    st.num_sta = h->num_sta;
    snprintf(st.address, sizeof(st.address), "%s", h->address);
    st.owner = h->owner;
    st.seq = ++h->seq;

    char buf[HOSTAPD_STATE_MAX];
    int n = hostapd_state_format(&st, buf, sizeof(buf));
    if (n > 0) h->env->publish(h->env->ctx, buf, (size_t)n);
}

static void refresh_status(hostapd_t *h)
{
    duneos_wifi_ap_status_t s;
    memset(&s, 0, sizeof(s));
    if (h->env->ap_status(h->env->ctx, &s) != 0) return;
    h->num_sta = s.up ? s.stations : 0;
    snprintf(h->address, sizeof(h->address), "%s", s.up ? s.ip : "");
    h->owner = s.up ? s.owner_pid : 0;
    h->status_at = h->env->now_ms(h->env->ctx);
}

static void wipe_secrets(hostapd_t *h)
{
    conf_wipe(h->work.psk, sizeof(h->work.psk));
    conf_wipe(h->cfg.psk, sizeof(h->cfg.psk));
    conf_wipe(h->text, sizeof(h->text));
}

/* The file that wins: the path argument, else /data over /etc. A file that exists and does
 * not parse is not skipped for the next one. */
static int load(hostapd_t *h)
{
    int n;
    const char *used = h->path_arg ? h->path_arg : HOSTAPD_DATA_CONF;
    n = h->env->read_file(h->env->ctx, used, h->text, sizeof(h->text));
    if (!h->path_arg && n == -ENOENT) {
        used = HOSTAPD_ETC_CONF;
        n = h->env->read_file(h->env->ctx, used, h->text, sizeof(h->text));
    }
    if (n < 0) {
        if (n == -E2BIG) {
            char msg[HOSTAPD_ERR_MAX];
            snprintf(msg, sizeof(msg), "hostapd: %.64s is larger than %d bytes", used, HOSTAPD_TEXT_MAX);
            set_detail(h, msg);
        } else {
            set_detail(h, n == -ENOENT ? "hostapd: no configuration file" : "hostapd: cannot read the configuration file");
        }
        return n;
    }
    h->text[n] = '\0';

    char err[HOSTAPD_ERR_MAX];
    int rc = hostapd_conf_parse(h->text, &h->work, err, sizeof(err));
    conf_wipe(h->text, sizeof(h->text));
    if (rc != 0) {
        set_detail(h, err);
        say(h, err);
        return -EINVAL;
    }
    return 0;
}

static void schedule_retry(hostapd_t *h)
{
    unsigned i = h->retry_idx < HOSTAPD_RETRY_STEPS ? h->retry_idx : HOSTAPD_RETRY_STEPS - 1;
    h->retry_at = h->env->now_ms(h->env->ctx) + s_retry_s[i] * 1000u;
    h->retry_idx++;
    h->retry_pending = true;
}

/* Starts the AP from h->work. */
static void start_work(hostapd_t *h, bool link_only)
{
    uint32_t addr = 0;
    bool statik = link_only || h->env->if_static(h->env->ctx, &addr) > 0;
    unsigned flags = h->work.flags | (statik ? DUNEOS_WIFI_AP_LINK_ONLY : 0);

    int rc = h->env->ap_start(h->env->ctx, h->work.ssid, h->work.open ? NULL : h->work.psk,
                              h->work.channel, flags);
    conf_wipe(h->work.psk, sizeof(h->work.psk));

    h->cfg = h->work;
    h->retry_pending = false;
    h->desired = true;
    if (rc == 0) {
        h->up = true;
        h->builtin = !statik;
        h->err = 0;
        h->detail[0] = '\0';
        h->retry_idx = 0;
        log_repeat_ok(&h->fails);
        refresh_status(h);
        return;
    }

    h->up = false;
    h->err = -rc;
    h->detail[0] = '\0';
    h->num_sta = 0;
    h->address[0] = '\0';
    h->owner = 0;
    if (rc == -EBUSY) {
        duneos_wifi_ap_status_t s;
        memset(&s, 0, sizeof(s));
        if (h->env->ap_status(h->env->ctx, &s) == 0) h->owner = s.owner_pid;
    } else if (rc == -ENOMEM || rc == -EIO) {
        schedule_retry(h);
    } else if (rc == -ENOTSUP) {
        snprintf(h->detail, sizeof(h->detail), "hostapd: key '%s' is not supported by this radio",
                 h->work.radio_key);
    }
    if (log_repeat_failed(&h->fails)) say(h, "hostapd: the AP did not start");
}

static void enable(hostapd_t *h)
{
    if (h->up) return;
    h->retry_idx = 0;
    int rc = load(h);
    if (rc != 0) {
        h->err = -rc;
        h->desired = false;
        h->retry_pending = false;
        return;
    }
    start_work(h, false);
}

static void disable(hostapd_t *h)
{
    h->desired = false;
    h->retry_pending = false;
    if (h->up) {
        h->env->ap_stop(h->env->ctx);
        h->up = false;
        h->num_sta = 0;
        h->address[0] = '\0';
        h->owner = 0;
    }
    h->err = 0;
    h->detail[0] = '\0';
}

static void reload(hostapd_t *h)
{
    int rc = load(h);
    if (rc != 0) {
        h->err = -rc;
        wipe_secrets(h);
        return;
    }
    if (!h->desired && !h->up) {
        h->err = 0;
        h->detail[0] = '\0';
        conf_wipe(h->work.psk, sizeof(h->work.psk));
        return;
    }
    if (h->up && hostapd_conf_same(&h->cfg, &h->work)) {
        h->err = 0;
        h->detail[0] = '\0';
        conf_wipe(h->work.psk, sizeof(h->work.psk));
        return;
    }
    if (h->up) {
        h->env->ap_stop(h->env->ctx);
        h->up = false;
    }
    h->retry_idx = 0;
    start_work(h, false);
}

void hostapd_init(hostapd_t *h, const hostapd_env_t *env, const char *path_arg)
{
    memset(h, 0, sizeof(*h));
    h->env = env;
    h->path_arg = path_arg;
    enable(h);
    wipe_secrets(h);
    publish(h);
}

void hostapd_verb(hostapd_t *h, const char *verb)
{
    if (strcmp(verb, "ENABLE") == 0) {
        enable(h);
    } else if (strcmp(verb, "DISABLE") == 0) {
        disable(h);
    } else if (strcmp(verb, "RELOAD") == 0) {
        reload(h);
    } else if (strcmp(verb, "STATUS") != 0) {
        return;
    }
    wipe_secrets(h);
    publish(h);
}

static bool follow_address(hostapd_t *h)
{
    uint32_t addr = 0;
    if (h->env->if_static(h->env->ctx, &addr) <= 0 || addr == BUILTIN_ADDR) return false;

    if (load(h) == 0) {
        h->env->ap_stop(h->env->ctx);
        h->up = false;
        start_work(h, true);
    }
    wipe_secrets(h);
    return true;
}

void hostapd_tick(hostapd_t *h)
{
    uint32_t now = h->env->now_ms(h->env->ctx);
    bool changed = false;

    if (h->up && (int32_t)(now - h->status_at) >= (int32_t)STATUS_EVERY_MS) {
        int sta = h->num_sta;
        char addr[16];
        snprintf(addr, sizeof(addr), "%s", h->address);
        duneos_wifi_ap_status_t s;
        memset(&s, 0, sizeof(s));
        if (h->env->ap_status(h->env->ctx, &s) == 0) {
            h->status_at = now;
            if (!s.up) {
                h->up = false;
                h->desired = false;
                h->num_sta = 0;
                h->address[0] = '\0';
                h->owner = 0;
                changed = true;
            } else {
                h->num_sta = s.stations;
                snprintf(h->address, sizeof(h->address), "%s", s.ip);
                h->owner = s.owner_pid;
                changed = sta != h->num_sta || strcmp(addr, h->address) != 0;
            }
        }
    }

    if (h->up && h->builtin) {
        if (follow_address(h)) changed = true;
    } else if (!h->up && h->desired && h->retry_pending && (int32_t)(now - h->retry_at) >= 0) {
        if (load(h) == 0) {
            start_work(h, false);
        } else {
            h->desired = false;
            h->retry_pending = false;
            h->err = EINVAL;
        }
        wipe_secrets(h);
        changed = true;
    }

    if (changed) publish(h);
}
