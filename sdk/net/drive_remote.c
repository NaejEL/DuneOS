/* The drive-remote protocol — see <duneos/drive_remote.h>. Pure: no I/O, no allocation. */

#include "duneos/drive_remote.h"

#include <string.h>

static bool is_alnum(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

/* The value of `name` in a `a=1&b=2` query, copied into out. Its length, or -1 when the
 * parameter is absent or does not fit. A value is never percent-decoded: every legal one
 * is made of characters that need no escape. */
static int query_value(const char *query, const char *name, char *out, size_t outsz)
{
    size_t nlen = strlen(name);
    const char *p = query ? query : "";
    while (*p) {
        const char *amp = strchr(p, '&');
        size_t plen = amp ? (size_t)(amp - p) : strlen(p);
        if (plen > nlen && p[nlen] == '=' && memcmp(p, name, nlen) == 0) {
            size_t vlen = plen - nlen - 1;
            if (vlen + 1 > outsz) return -1;
            memcpy(out, p + nlen + 1, vlen);
            out[vlen] = '\0';
            return (int)vlen;
        }
        p += plen;
        if (*p == '&') p++;
    }
    return -1;
}

/* [+-]?digits[.digits], at most 9 digits, nothing else. */
static bool parse_unit(const char *s, float *out)
{
    bool neg = *s == '-';
    if (neg || *s == '+') s++;
    long whole = 0, den = 1;
    int digits = 0;
    bool dot = false;
    for (; *s; s++) {
        if (*s == '.' && !dot && digits > 0) {
            dot = true;
            if (s[1] < '0' || s[1] > '9') return false;
            continue;
        }
        if (*s < '0' || *s > '9' || ++digits > 9) return false;
        whole = whole * 10 + (*s - '0');
        if (dot) den *= 10;
    }
    if (digits == 0 || whole > den) return false;
    float v = (float)whole / (float)den;
    *out = neg ? -v : v;
    return true;
}

static bool parse_seq(const char *s, uint32_t *out)
{
    if (*s == '\0') return false;
    uint32_t v = 0;
    for (; *s; s++) {
        uint32_t d = (uint32_t)(*s - '0');
        if (d > 9 || v > (0xFFFFFFFFu - d) / 10) return false;
        v = v * 10 + d;
    }
    *out = v;
    return true;
}

static bool client_valid(const char *c)
{
    size_t n = strlen(c);
    if (n < 1 || n > DRIVE_REMOTE_CLIENT_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        if (!is_alnum(c[i])) return false;
    }
    return true;
}

static uint32_t elapsed(uint32_t now, uint32_t then)
{
    return (uint32_t)(now - then);
}

void drive_remote_init(drive_remote_t *d)
{
    memset(d, 0, sizeof(*d));
}

void drive_remote_token_make(drive_remote_t *d, const uint8_t bytes[DRIVE_REMOTE_TOKEN_BYTES])
{
    static const char alphabet[] = DRIVE_REMOTE_ALPHABET;
    for (int i = 0; i < DRIVE_REMOTE_TOKEN_LEN; i++) d->token[i] = alphabet[bytes[i] & 31u];
    d->token[DRIVE_REMOTE_TOKEN_LEN] = '\0';
    d->have_token = true;
    d->has_driver = false;
    d->bad_n = 0;
    d->locked = false;
}

const char *drive_remote_token(const drive_remote_t *d)
{
    return d->have_token ? d->token : "";
}

int drive_remote_parse_cmd(const char *query, drive_remote_cmd_t *out)
{
    char v[DRIVE_REMOTE_CLIENT_MAX + 2];
    drive_remote_cmd_t c;
    memset(&c, 0, sizeof(c));

    if (query_value(query, "s", v, sizeof(v)) < 0 || !parse_unit(v, &c.speed)) return 400;
    if (query_value(query, "t", v, sizeof(v)) < 0 || !parse_unit(v, &c.turn)) return 400;
    if (query_value(query, "q", v, sizeof(v)) < 0 || !parse_seq(v, &c.seq)) return 400;
    if (query_value(query, "c", v, sizeof(v)) < 0 || !client_valid(v)) return 400;
    memcpy(c.client, v, strlen(v) + 1);
    *out = c;
    return 0;
}

/* 0 when the request may go on, 429 while locked out, 403 for a missing or wrong token. */
static int gate(drive_remote_t *d, uint32_t now, const char *query)
{
    if (d->locked) {
        if ((int32_t)(d->lock_until_ms - now) > 0) return 429;
        d->locked = false;
        d->bad_n = 0;
    }

    char k[DRIVE_REMOTE_TOKEN_LEN + 2];
    int n = query_value(query, "k", k, sizeof(k));
    unsigned diff = (unsigned)(n != DRIVE_REMOTE_TOKEN_LEN) | (unsigned)!d->have_token;
    for (int i = 0; i < DRIVE_REMOTE_TOKEN_LEN; i++) {
        diff |= (unsigned)((unsigned char)(n > i ? k[i] : 0) ^ (unsigned char)d->token[i]);
    }
    if (diff == 0) return 0;

    int kept = 0;
    for (int i = 0; i < d->bad_n; i++) {
        if (elapsed(now, d->bad_ms[i]) < DRIVE_REMOTE_LOCK_WINDOW_MS) d->bad_ms[kept++] = d->bad_ms[i];
    }
    d->bad_n = kept;
    d->bad_ms[d->bad_n++] = now;
    if (d->bad_n >= DRIVE_REMOTE_LOCK_TRIES) {
        d->locked = true;
        d->lock_until_ms = now + DRIVE_REMOTE_LOCK_MS;
        d->bad_n = 0;
    }
    return 403;
}

static drive_remote_result_t reply(int status)
{
    drive_remote_result_t r;
    memset(&r, 0, sizeof(r));
    r.status = status;
    r.action = -1;
    return r;
}

static bool lease_held(const drive_remote_t *d, uint32_t now)
{
    return d->has_driver && elapsed(now, d->last_cmd_ms) < DRIVE_REMOTE_LEASE_MS;
}

drive_remote_result_t drive_remote_command(drive_remote_t *d, uint32_t now_ms, const char *query,
                                           const char *const *actions, int n_actions)
{
    int g = gate(d, now_ms, query);
    if (g != 0) return reply(g);

    drive_remote_cmd_t cmd;
    if (drive_remote_parse_cmd(query, &cmd) != 0) return reply(400);

    int action = -1;
    char name[24];
    if (query_value(query, "a", name, sizeof(name)) >= 0) {
        for (int i = 0; i < n_actions && actions; i++) {
            if (strcmp(actions[i], name) == 0) action = i;
        }
        if (action < 0) return reply(400);
    }

    bool held = lease_held(d, now_ms);
    bool same = held && strcmp(d->driver, cmd.client) == 0;
    if (held && !same) return reply(409);

    drive_remote_result_t r = reply(200);
    r.drv = true;
    if (same && cmd.seq <= d->seq) return r;

    if (!same) {
        memcpy(d->driver, cmd.client, strlen(cmd.client) + 1);
        d->has_driver = true;
        r.lease_taken = true;
    }
    d->seq = cmd.seq;
    d->last_cmd_ms = now_ms;
    r.post = true;
    r.speed = cmd.speed;
    r.turn = cmd.turn;
    r.action = action;
    return r;
}

drive_remote_result_t drive_remote_status(drive_remote_t *d, uint32_t now_ms, const char *query)
{
    int g = gate(d, now_ms, query);
    if (g != 0) return reply(g);

    drive_remote_result_t r = reply(200);
    char c[DRIVE_REMOTE_CLIENT_MAX + 2];
    if (query_value(query, "c", c, sizeof(c)) >= 0 && client_valid(c))
        r.drv = lease_held(d, now_ms) && strcmp(d->driver, c) == 0;
    return r;
}

bool drive_remote_expired(drive_remote_t *d, uint32_t now_ms)
{
    if (!d->has_driver || elapsed(now_ms, d->last_cmd_ms) < DRIVE_REMOTE_LEASE_MS) return false;
    d->has_driver = false;
    return true;
}

drive_remote_result_t drive_remote_end(drive_remote_t *d)
{
    d->has_driver = false;
    drive_remote_result_t r = reply(200);
    r.post = true;
    return r;
}

int drive_remote_actions_json(const char *const *actions, int n_actions, char *out, size_t outsz)
{
    size_t w = 0;
    const char head[] = "{\"actions\":[";
    if (outsz < sizeof(head) + 3) return -1;
    memcpy(out, head, sizeof(head) - 1);
    w = sizeof(head) - 1;
    for (int i = 0; i < n_actions; i++) {
        size_t n = strlen(actions[i]);
        for (size_t j = 0; j < n; j++) {
            if (!is_alnum(actions[i][j]) && actions[i][j] != '_' && actions[i][j] != '-') return -1;
        }
        if (w + n + 4 + 3 > outsz) return -1;
        if (i > 0) out[w++] = ',';
        out[w++] = '"';
        memcpy(out + w, actions[i], n);
        w += n;
        out[w++] = '"';
    }
    if (w + 3 > outsz) return -1;
    out[w++] = ']';
    out[w++] = '}';
    out[w] = '\0';
    return (int)w;
}
