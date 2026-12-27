#include "hosted_rpc.h"

#include <errno.h>
#include <string.h>

/* ---- requests -------------------------------------------------------------------- */

enum { MSG_KIND = 1, MSG_ID = 2, MSG_UID = 3 };

/* The requests that Espressif's host sends without a body, and without their kind, like all of them. */
static bool has_no_body(uint16_t call)
{
    switch (call) {
    case HOSTED_UPDATE_SWITCH: case HOSTED_UPDATE_BEGIN: case HOSTED_UPDATE_END: case HOSTED_WIFI_DEINIT:
    case HOSTED_WIFI_START:    case HOSTED_WIFI_STOP:    case HOSTED_CONNECT:    case HOSTED_DISCONNECT:
    case HOSTED_SCAN_COUNT:    case HOSTED_SCAN_CLEAR:   case HOSTED_STATION_AP: case HOSTED_GET_CHANNEL:
    case HOSTED_AP_STATIONS:
        return true;
    default:
        return false;
    }
}

size_t hosted_request_encode(uint8_t *buf, size_t cap, uint32_t uid, const hosted_request_t *rq)
{
    pb_writer_t w = { .buf = buf, .cap = cap };
    pb_int(&w, MSG_ID, rq->call);
    pb_int(&w, MSG_UID, uid);
    if (!rq->body && has_no_body(rq->call)) return w.full ? 0 : w.len;
    size_t body = pb_open(&w, rq->call);        /* the body's field has the number of the call */
    if (rq->body) rq->body(&w, rq->arg);
    else          pb_int(&w, 1, rq->num);
    pb_close(&w, body);
    return w.full ? 0 : w.len;
}

/* ESP-IDF's defaults for a companion, but for its NVS (field 11), left out: with it the firmware takes up
 * the network its flash remembers and joins that one first. It uses the rest for its own radio; `magic` is
 * the check of its esp_wifi_init(). */
void hosted_body_init(pb_writer_t *w, const void *none)
{
    (void)none;
    static const struct { uint8_t field; int32_t value; } setting[] = {
        { 1, 4 },           /* static receive buffers */
        { 2, 8 },           /* dynamic receive buffers */
        { 3, 1 },           /* transmit buffers: dynamic */
        { 5, 8 },           /* how many */
        { 15, 752 },        /* longest beacon */
        { 16, 8 },          /* short management buffers */
        { 17, 0x9a1 },      /* features: WPA3 and OWE, as a station and an access point */
        { 18, 1 },          /* sleeps while not associated */
        { 19, 7 },          /* encrypted ESP-NOW peers */
        { 20, 0x1f2f3f4f },
        { 22, 5 },          /* management receive buffers */
        { 23, 3 },          /* queues for triggered frames */
    };
    size_t cfg = pb_open(w, 1);
    for (size_t i = 0; i < sizeof setting / sizeof setting[0]; i++)
        pb_int(w, setting[i].field, setting[i].value);
    pb_close(w, cfg);
}

enum { FOR_STATION = 0, FOR_AP = 1 };

/* With its final zero, as the firmware's own type has it. */
static void put_text(pb_writer_t *w, unsigned field, const char *s)
{
    if (s) pb_bytes(w, field, s, strlen(s) + 1);
}

static void put_pmf(pb_writer_t *w, unsigned field, bool capable, bool required)
{
    size_t pmf = pb_open(w, field);
    pb_int(w, 1, capable);
    pb_int(w, 2, required);
    pb_close(w, pmf);
}

void hosted_body_station(pb_writer_t *w, const void *station)
{
    const hosted_station_t *s = station;
    pb_int(w, 1, FOR_STATION);
    size_t cfg = pb_open(w, 2), sta = pb_open(w, 2);
    put_text(w, 1, s->ssid);
    put_text(w, 2, s->key ? s->key : "");
    size_t least = pb_open(w, 9);
    pb_int(w, 2, s->least_auth);
    pb_close(w, least);
    put_pmf(w, 10, false, false);
    pb_close(w, sta);
    pb_close(w, cfg);
}

void hosted_body_ap(pb_writer_t *w, const void *ap)
{
    const hosted_ap_config_t *a = ap;
    pb_int(w, 1, FOR_AP);
    size_t cfg = pb_open(w, 2), body = pb_open(w, 1);
    put_text(w, 1, a->ssid);
    put_text(w, 2, a->key ? a->key : "");
    pb_int(w, 3, (int64_t)strlen(a->ssid));
    pb_int(w, 4, a->channel);
    pb_int(w, 5, a->auth);
    pb_int(w, 7, a->stations);
    pb_int(w, 9, a->cipher);
    put_pmf(w, 11, a->pmf_capable, a->pmf_required);
    pb_close(w, body);
    pb_close(w, cfg);
}

void hosted_body_scan(pb_writer_t *w, const void *scan)
{
    const hosted_scan_t *s = scan;
    if (!s->plain) {
        size_t cfg = pb_open(w, 1);
        pb_int(w, 4, s->hidden);
        pb_int(w, 5, s->passive);
        /* read without a look whether they are there */
        size_t times = pb_open(w, 6);
        pb_close(w, pb_open(w, 1));
        pb_close(w, times);
        pb_close(w, pb_open(w, 8));     /* channels: all */
        pb_close(w, cfg);
    }
    pb_int(w, 2, 1);                    /* the reply comes when the scan is over */
    pb_int(w, 3, !s->plain);
}

void hosted_body_update(pb_writer_t *w, const void *blob)
{
    const hosted_blob_t *b = blob;
    pb_bytes(w, 1, b->data, b->len);
}

/* ---- replies and events ----------------------------------------------------------- */

#define REPLY_BASE 512u

int hosted_msg_open(const uint8_t *p, size_t n, hosted_msg_t *out)
{
    *out = (hosted_msg_t){ 0 };
    pb_reader_t r = pb_reader(p, n);
    pb_field_t  f;
    unsigned    body = 0, id = 0;
    while (pb_next(&r, &f)) {
        if (f.nested) {
            body      = f.field;
            out->body = f.data;
            out->len  = f.len;
        } else if (f.field == MSG_KIND) {
            out->kind = (uint8_t)f.num;
        } else if (f.field == MSG_ID) {
            id = (unsigned)f.num;
        } else if (f.field == MSG_UID) {
            out->uid = (uint32_t)f.num;
        }
    }
    if (r.bad || id > UINT16_MAX) return -EBADMSG;
    if (out->kind == HOSTED_REPLY) {
        if (id < REPLY_BASE) return -EBADMSG;
        out->id = id == REPLY_BASE ? 0 : (uint16_t)(id - 256u);
    } else if (out->kind == HOSTED_EVENT) {
        out->id = (uint16_t)id;
    } else {
        return -EBADMSG;
    }
    if (body != id && out->body) return -EBADMSG;
    return 0;
}

/* Field `field` of `p`, false when it is not there. */
static bool find(const uint8_t *p, size_t n, unsigned field, pb_field_t *out)
{
    pb_reader_t r = pb_reader(p, n);
    bool        found = false;
    pb_field_t  f;
    while (pb_next(&r, &f))
        if (f.field == field) {
            *out  = f;
            found = true;
        }
    return found && !r.bad;
}

static int64_t int_of(const uint8_t *p, size_t n, unsigned field)
{
    pb_field_t f;
    return find(p, n, field, &f) && !f.nested ? (int64_t)f.num : 0;
}

/* At most `cap` bytes; how many. */
static size_t bytes_of(const uint8_t *p, size_t n, unsigned field, void *out, size_t cap)
{
    pb_field_t f;
    if (!find(p, n, field, &f) || !f.nested) return 0;
    size_t k = f.len < cap ? f.len : cap;
    memcpy(out, f.data, k);
    return k;
}

/* Espressif's error numbers. */
static int errno_of(int64_t err)
{
    switch (err) {
    case 0:      return 0;
    case 0x101:  return -ENOMEM;
    case 0x102:  return -EINVAL;
    case 0x103:  return -EBUSY;
    case 0x105:  return -ENODEV;
    case 0x106:  return -ENOTSUP;
    case 0x107:  return -ETIMEDOUT;
    case 0x3001: return -ENODEV;        /* not initialised */
    case 0x3002: return -ENETDOWN;      /* not started */
    case 0x3006: return -EBUSY;
    case 0x3007: return -ENOTCONN;
    case 0x300a: return -EINVAL;        /* the name of the network */
    case 0x300b: return -EINVAL;        /* the key */
    case 0x300c: return -ETIMEDOUT;
    case 0x300f: return -ENOTCONN;
    default:     return -EIO;
    }
}

int hosted_reply_status(const hosted_msg_t *m)
{
    if (m->id == 0) return -ENOTSUP;
    pb_reader_t r = pb_reader(m->body, m->len);
    pb_field_t  f;
    while (pb_next(&r, &f)) {}
    if (r.bad) return -EBADMSG;
    return errno_of(hosted_reply_int(m, m->id == HOSTED_GET_MAC ? 2 : 1));
}

int64_t hosted_reply_int(const hosted_msg_t *m, unsigned field)
{
    return int_of(m->body, m->len, field);
}

int hosted_reply_mac(const hosted_msg_t *m, uint8_t mac[6])
{
    return bytes_of(m->body, m->len, 1, mac, 6) == 6 ? 0 : -EBADMSG;
}

static void ap_of(const uint8_t *p, size_t n, hosted_ap_t *out)
{
    *out = (hosted_ap_t){ 0 };
    (void)bytes_of(p, n, 1, out->bssid, sizeof out->bssid);
    (void)bytes_of(p, n, 2, out->ssid, sizeof out->ssid - 1);
    out->channel = (uint8_t)int_of(p, n, 3);
    out->rssi    = (int8_t)int_of(p, n, 5);
    out->auth    = (uint8_t)int_of(p, n, 6);
}

int hosted_reply_aps(const hosted_msg_t *m, hosted_ap_t *out, int max)
{
    unsigned    list = m->id == HOSTED_STATION_AP ? 2 : 3;
    pb_reader_t r = pb_reader(m->body, m->len);
    pb_field_t  f;
    int         n = 0;
    while (n < max && pb_next(&r, &f))
        if (f.field == list && f.nested) ap_of(f.data, f.len, &out[n++]);
    return n;
}

/* The firmware sends its whole table; the count is beside it. */
int hosted_reply_stations(const hosted_msg_t *m, uint8_t (*macs)[6], int max)
{
    pb_field_t f;
    if (!find(m->body, m->len, 2, &f) || !f.nested) return 0;
    int64_t     num = int_of(f.data, f.len, 2);
    pb_reader_t r = pb_reader(f.data, f.len);
    int         n = 0;
    while (n < max && n < num && pb_next(&r, &f))
        if (f.field == 1 && f.nested && bytes_of(f.data, f.len, 1, macs[n], 6) == 6) n++;
    return n;
}

int hosted_event_parse(const hosted_msg_t *m, hosted_event_t *out)
{
    *out = (hosted_event_t){ 0 };
    pb_field_t f;
    switch (m->id) {
    case HOSTED_EV_AP_JOINED:
    case HOSTED_EV_AP_LEFT:
        return bytes_of(m->body, m->len, 2, out->mac, 6) == 6 ? 0 : -EBADMSG;
    case HOSTED_EV_WIFI:
        out->wifi = (int32_t)int_of(m->body, m->len, 2);
        return 0;
    case HOSTED_EV_SCAN_DONE:
        if (find(m->body, m->len, 2, &f) && f.nested) out->status = (uint32_t)int_of(f.data, f.len, 1);
        return 0;
    case HOSTED_EV_DISCONNECTED:
        if (find(m->body, m->len, 2, &f) && f.nested) out->reason = (uint32_t)int_of(f.data, f.len, 4);
        return 0;
    default:
        return 0;
    }
}
