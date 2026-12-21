#include "bala_remote.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

const char *const bala_remote_actions[BALA_REMOTE_ACTIONS] = {
    "r90", "l90", "r180", "l180", "spin", "fwd", "back",
};

static const bala_trick_id_t s_action_ids[BALA_REMOTE_ACTIONS] = {
    BALA_TRICK_TURN_R90, BALA_TRICK_TURN_L90, BALA_TRICK_TURN_R180, BALA_TRICK_TURN_L180,
    BALA_TRICK_SPIN_R360, BALA_TRICK_STEP_FWD, BALA_TRICK_STEP_BACK,
};

bala_trick_id_t bala_remote_trick_id(const char *name)
{
    for (int i = 0; i < BALA_REMOTE_ACTIONS; i++) {
        if (strcmp(bala_remote_actions[i], name) == 0) return s_action_ids[i];
    }
    return BALA_TRICK_NONE;
}

const char *bala_remote_trick_name(bala_trick_id_t id)
{
    for (int i = 0; i < BALA_REMOTE_ACTIONS; i++) {
        if (s_action_ids[i] == id) return bala_remote_actions[i];
    }
    return "";
}

const char *bala_remote_why(bala_trick_reason_t r)
{
    static const char text[] = "\0not_running\0not_upright\0too_fast\0busy";
    if ((unsigned)r > BALA_TRICK_BUSY) return "unknown";
    const char *t = text;
    for (unsigned i = 0; i < (unsigned)r; i++) t += strlen(t) + 1;
    return t;
}

int bala_remote_urls(const bala_net_addr_t *addrs, int n, uint16_t port, const char *token,
                     bala_remote_urls_t *out)
{
    char portpart[8] = "";
    if (port != 80) snprintf(portpart, sizeof(portpart), ":%u", (unsigned)port);
    out->count = 0;
    for (int i = 0; i < n && out->count < BALA_REMOTE_ADDR_MAX; i++) {
        uint32_t a = addrs[i].addr;
        if (a == 0 || (a >> 24) == 127) continue;
        snprintf(out->url[out->count++], BALA_REMOTE_URL_MAX, "http://%u.%u.%u.%u%s/?k=%s",
                 (unsigned)(a >> 24), (unsigned)((a >> 16) & 255u), (unsigned)((a >> 8) & 255u),
                 (unsigned)(a & 255u), portpart, token);
    }
    return out->count;
}

/* v with `dec` decimals, rounded away from zero, as text; |v| is held to 99999. */
enum { FIXED_SZ = 24 };

static void fixed(char *b, float v, int dec)
{
    if (v != v) v = 0.0f;
    if (v > 99999.0f) v = 99999.0f;
    if (v < -99999.0f) v = -99999.0f;
    int scale = dec == 2 ? 100 : 10;
    long c = (long)(v * (float)scale + (v >= 0.0f ? 0.5f : -0.5f));
    long a = c < 0 ? -c : c;
    snprintf(b, FIXED_SZ, "%s%ld.%0*ld", c < 0 ? "-" : "", a / scale, dec, a % scale);
}

int bala_remote_status_json(const bala_remote_status_t *st, bool drv, uint32_t seq, char *out,
                            size_t outsz)
{
    char tilt[FIXED_SZ], trim[FIXED_SZ], head[FIXED_SZ], spd[FIXED_SZ], trn[FIXED_SZ], bat[8];
    fixed(tilt, st->tilt, 1);
    fixed(trim, st->trim, 1);
    fixed(head, st->heading, 1);
    fixed(spd, st->speed, 2);
    fixed(trn, st->turn, 2);
    if (st->bat >= 0 && st->bat <= 100) snprintf(bat, sizeof(bat), "%d", st->bat);
    else snprintf(bat, sizeof(bat), "null");
    int n = snprintf(out, outsz,
                     "{\"mode\":\"%s\",\"motors\":%d,\"tilt\":%s,\"trim\":%s,\"heading\":%s,"
                     "\"speed\":%s,\"turn\":%s,\"trick\":\"%s\",\"why\":\"%s\",\"bat\":%s,"
                     "\"drv\":%d,\"seq\":%lu}",
                     bala_mode_name(st->mode), st->motors ? 1 : 0, tilt, trim, head, spd, trn,
                     bala_remote_trick_name(st->trick), bala_remote_why(st->why), bat, drv ? 1 : 0,
                     (unsigned long)seq);
    if (n < 0 || (size_t)n >= outsz) return -ENOSPC;
    return n;
}

void bala_remote_init(bala_remote_t *r, const bala_remote_ops_t *ops, uint16_t port)
{
    memset(r, 0, sizeof(*r));
    r->ops = ops;
    r->port = port;
    r->state = BALA_REMOTE_OFF;
    r->st.bat = -1;
    drive_remote_init(&r->dr);
}

void bala_remote_set_page(bala_remote_t *r, const char *path)
{
    snprintf(r->page_path, sizeof(r->page_path), "%s", path);
}

static void clear_err(bala_remote_t *r)
{
    r->retry_pending = false;
    r->err = 0;
    r->err_said = 0;
    r->err_logged = false;
}

/* What the screen's remote row says goes to stdout too: a background bala has no screen to read. */
static void say_row(bala_remote_t *r)
{
    char row[64], line[80];
    snprintf(line, sizeof(line), "bala: %s", bala_remote_row(r, row, sizeof(row)));
    r->ops->out(r->ops->ctx, line);
}

static void log_off(bala_remote_t *r, const char *reason)
{
    char line[64];
    snprintf(line, sizeof(line), "bala: remote off (%s)", reason);
    r->ops->log(r->ops->ctx, line);
}

/* The one zero command and the one log line of every way the remote stops serving. */
static void stop_serving(bala_remote_t *r, const char *reason)
{
    drive_remote_result_t end = drive_remote_end(&r->dr);
    r->ops->post(r->ops->ctx, end.speed, end.turn);
    log_off(r, reason);
    r->urls.count = 0;
}

void bala_remote_switch(bala_remote_t *r, bool on, const char *reason)
{
    const bala_remote_ops_t *o = r->ops;
    if (on) {
        if (r->enabled) return;
        uint8_t bytes[DRIVE_REMOTE_TOKEN_BYTES];
        if (o->entropy(o->ctx, bytes, sizeof(bytes)) != 0) {
            r->no_entropy = true;
            r->state = BALA_REMOTE_OFF;
            say_row(r);
            return;
        }
        r->no_entropy = false;
        drive_remote_token_make(&r->dr, bytes);
        r->enabled = true;
        r->state = BALA_REMOTE_WAIT;
        r->cmds = r->rej = 0;
        clear_err(r);
        r->addr_polled = false;
        r->urls.count = 0;
        o->log(o->ctx, "bala: remote on");
        return;
    }
    r->no_entropy = false;
    if (!r->enabled) return;
    if (r->state >= BALA_REMOTE_LISTEN) o->unlisten(o->ctx);
    stop_serving(r, reason);
    r->enabled = false;
    r->state = BALA_REMOTE_OFF;
}

static void announce(bala_remote_t *r)
{
    char line[BALA_REMOTE_URL_MAX + 16];
    for (int i = 0; i < r->urls.count; i++) {
        snprintf(line, sizeof(line), "bala: remote %s", r->urls.url[i]);
        r->ops->out(r->ops->ctx, line);
    }
}

void bala_remote_tick(bala_remote_t *r)
{
    if (!r->enabled) return;
    const bala_remote_ops_t *o = r->ops;
    uint32_t now = o->now_ms(o->ctx);

    if (r->state == BALA_REMOTE_DRIVE && drive_remote_expired(&r->dr, now)) {
        o->log(o->ctx, "bala: remote driver lost");
        o->post(o->ctx, 0.0f, 0.0f);
        r->lost_ms = now ? now : 1;
        r->state = BALA_REMOTE_LISTEN;
    }
    if (r->addr_polled && (int32_t)(now - r->addr_at_ms) < BALA_REMOTE_ADDR_POLL_MS) return;
    r->addr_polled = true;
    r->addr_at_ms = now;

    bala_net_addr_t addrs[BALA_REMOTE_ADDR_MAX + 2];
    int n = o->addrs(o->ctx, addrs, (int)(sizeof(addrs) / sizeof(addrs[0])));
    if (n < 0) n = 0;
    int count = bala_remote_urls(addrs, n, r->port, drive_remote_token(&r->dr), &r->urls);

    if (r->state == BALA_REMOTE_WAIT) {
        if (count == 0) {
            clear_err(r);
            return;
        }
        if (r->retry_pending && (int32_t)(now - r->retry_at_ms) < 0) return;
        int rc = o->listen(o->ctx, r->port);
        if (rc == 0) {
            r->state = BALA_REMOTE_LISTEN;
            clear_err(r);
            announce(r);
            return;
        }
        r->err = rc < 0 ? -rc : rc;
        if (r->err != r->err_said) {
            r->err_said = r->err;
            say_row(r);
        }
        r->retry_pending = true;
        r->retry_at_ms = now + BALA_REMOTE_RETRY_MS;
        if (!r->err_logged) {
            r->err_logged = true;
            stop_serving(r, "listen");
        }
        return;
    }

    if (count == 0) {
        o->unlisten(o->ctx);
        stop_serving(r, "no address");
        r->state = BALA_REMOTE_WAIT;
    }
}

void bala_remote_set_status(bala_remote_t *r, const bala_run_snap_t *s, int bat_pct)
{
    r->st.mode = s->s.mode;
    r->st.motors = s->s.motors_on;
    r->st.tilt = s->s.tilt_deg;
    r->st.trim = s->s.trim_deg;
    r->st.heading = s->s.heading_deg;
    r->st.speed = s->cmd_speed;
    r->st.turn = s->cmd_turn;
    r->st.trick = s->trick_id;
    r->st.why = s->trick_reason;
    r->st.bat = bat_pct;
}

static const uint8_t s_err_num[] = { EACCES, EADDRNOTAVAIL, ENOMEM, ENOBUFS, ENETDOWN, EINVAL, EMFILE, ENFILE };
static const char s_err_name[] = "EACCES\0EADDRNOTAVAIL\0ENOMEM\0ENOBUFS\0ENETDOWN\0EINVAL\0EMFILE\0ENFILE";

static const char *errname(int e)
{
    const char *n = s_err_name;
    for (size_t i = 0; i < sizeof(s_err_num); i++, n += strlen(n) + 1) {
        if (s_err_num[i] == e) return n;
    }
    return NULL;
}

const char *bala_remote_row(const bala_remote_t *r, char *buf, size_t n)
{
    char tmp[24];
    const char *t = "driver connected";
    const char *name;
    if (r->no_entropy) t = "no entropy";
    else if (r->state == BALA_REMOTE_OFF) t = "off";
    else if (r->state == BALA_REMOTE_LISTEN && r->urls.count > 0) {
        snprintf(buf, n, "%s", r->urls.url[0]);
        return buf;
    } else if (r->state == BALA_REMOTE_WAIT) {
        t = tmp;
        if (r->err == EADDRINUSE) snprintf(tmp, sizeof(tmp), "port %u in use", (unsigned)r->port);
        else if (r->err == 0) t = "waiting for network";
        else if ((name = errname(r->err)) != NULL) t = name;
        else snprintf(tmp, sizeof(tmp), "error %d", r->err);
    }
    snprintf(buf, n, "remote: %s", t);
    return buf;
}

static void reply_json(bala_remote_t *r, httpd_response_t *resp, int status, bool drv)
{
    int n = bala_remote_status_json(&r->st, drv, r->dr.seq, r->body, sizeof(r->body));
    resp->status = status;
    resp->content_type = "application/json";
    resp->body = r->body;
    resp->body_len = n > 0 ? (size_t)n : 0;
}

void bala_remote_h_cmd(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    bala_remote_t *r = ctx;
    const bala_remote_ops_t *o = r->ops;
    drive_remote_result_t res = drive_remote_command(&r->dr, o->now_ms(o->ctx), req->query,
                                                     bala_remote_actions, BALA_REMOTE_ACTIONS);
    if (res.post) o->post(o->ctx, res.speed, res.turn);
    if (res.action >= 0) o->trick(o->ctx, s_action_ids[res.action]);
    if (res.lease_taken && r->state == BALA_REMOTE_LISTEN) r->state = BALA_REMOTE_DRIVE;

    if (res.post) r->cmds++;
    else if (res.status != 200) r->rej++;

    if (res.status == 200 || res.status == 409) reply_json(r, resp, res.status, res.drv);
    else resp->status = res.status;
}

void bala_remote_h_status(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    bala_remote_t *r = ctx;
    drive_remote_result_t res = drive_remote_status(&r->dr, r->ops->now_ms(r->ops->ctx), req->query);
    if (res.status != 200) {
        r->rej++;
        resp->status = res.status;
        return;
    }
    reply_json(r, resp, 200, res.drv);
}

void bala_remote_h_actions(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req;
    (void)ctx;
    resp->status = 200;
    resp->content_type = "application/json";
    resp->body = BALA_REMOTE_ACTIONS_JSON;
    resp->body_len = sizeof(BALA_REMOTE_ACTIONS_JSON) - 1;
}

void bala_remote_h_page(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req;
    bala_remote_t *r = ctx;
    if (r->page_path[0] == '\0') {
        resp->status = 404;
        return;
    }
    resp->file_path = r->page_path;
    resp->content_type = "text/html; charset=utf-8";
}
