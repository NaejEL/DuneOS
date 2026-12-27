#pragma once
/*
 * The WiFi half of the simulated companion: what Espressif's firmware 2.3.2 answers to each request
 * (slave_control.c), over a small world of access points and stations. One thread, as its protocomm task:
 * a scan holds every other request back. A request that would crash the real one (`crashes`) is a failure
 * of the test that sent it.
 */
#include "c6_sim.h"
#include "hosted_rpc.h"

#include <stdio.h>

typedef struct { const char *ssid, *key; uint8_t bssid[6]; int rssi, channel, auth; } world_ap_t;

static struct {
    /* the world */
    world_ap_t world[80];
    int        world_n;
    uint8_t    joined[4][6];
    int        joined_n;
    /* the firmware's state */
    bool init, started, connected, storage_ram, plain_seen;
    int  mode, connected_to, ps;
    char ssid[33], key[65];             /* esp_wifi_get_config() */
    char flash_ssid[33], flash_key[65]; /* what its NVS remembers, taken up by an init that asks for it */
    char new_ssid[33], new_key[65];     /* new_wifi_config, while new_recvd */
    bool new_recvd, connecting;
    unsigned associations[80];          /* per access point of the world */
    int  least_auth;
    char ap_ssid[33], ap_key[65];
    int  ap_channel, ap_auth, ap_cipher, ap_max, ap_pmf;
    int  found;
    unsigned requests[400], updates, update_bytes, crashes;
    bool updating;
    uint32_t version;
    /* faults */
    int  fail_once[400];            /* the esp_err_t of the next answer to that call */
    int  break_scans;               /* that many scans end broken off, their event after the reply */
    int  silent;                    /* so many requests get no answer */
    int  late_ms;                   /* so many get it that late */
    unsigned late_n;
    bool no_hello, unknown_version, deaf;
    /* its receive side */
    uint8_t in[HOSTED_CONTROL_MAX];
    size_t  in_len;
    uint8_t queue[8][2048];
    size_t  queue_len[8];
    unsigned q_head, q_tail;
    pthread_t thread;
    bool      thread_up, configured;
    uint8_t   marks[2];
    void    (*on_eth)(uint8_t ifc, const uint8_t *f, size_t n);
} fw;

/* ---- sending --------------------------------------------------------------- */

static void fw_control(const char *endpoint, const pb_writer_t *w)
{
    static uint8_t all[HOSTED_CONTROL_MAX + 64];
    c6_lock();
    hosted_envelope(all, (uint16_t)w->len);
    memcpy(all + 3, endpoint, 6);
    memcpy(all + HOSTED_ENVELOPE, w->buf, w->len);
    size_t n = HOSTED_ENVELOPE + w->len;
    for (size_t at = 0; at < n; at += HOSTED_PAYLOAD_MAX) {
        size_t k = n - at > HOSTED_PAYLOAD_MAX ? HOSTED_PAYLOAD_MAX : n - at;
        c6_send(HOSTED_IF_CONTROL, at + k < n ? HOSTED_MORE_FRAGMENTS : 0, 0, all + at, k);
    }
    c6_unlock();
}

static size_t fw_open(pb_writer_t *w, uint8_t *buf, size_t cap, int kind, int id, uint32_t uid)
{
    *w = (pb_writer_t){ .buf = buf, .cap = cap };
    pb_int(w, 1, kind);
    pb_int(w, 2, id);
    pb_int(w, 3, uid);
    return pb_open(w, (unsigned)id);
}

static void fw_event_wifi(int number)
{
    uint8_t b[64];
    pb_writer_t w;
    size_t m = fw_open(&w, b, sizeof b, HOSTED_EVENT, HOSTED_EV_WIFI, 0);
    pb_int(&w, 2, number);
    pb_close(&w, m);
    fw_control("RPCEvt", &w);
}

static void fw_event_scan_done(int status)
{
    uint8_t b[64];
    pb_writer_t w;
    size_t m = fw_open(&w, b, sizeof b, HOSTED_EVENT, HOSTED_EV_SCAN_DONE, 0), d = pb_open(&w, 2);
    pb_int(&w, 1, status);
    pb_int(&w, 2, fw.found);
    pb_close(&w, d);
    pb_close(&w, m);
    fw_control("RPCEvt", &w);
}

static void fw_event_link(int id, const world_ap_t *ap, int reason)
{
    uint8_t b[160];
    pb_writer_t w;
    size_t m = fw_open(&w, b, sizeof b, HOSTED_EVENT, id, 0), d = pb_open(&w, 2);
    pb_bytes(&w, 1, fw.ssid, strlen(fw.ssid) + 1);
    pb_int(&w, 2, (int64_t)strlen(fw.ssid));
    if (ap) pb_bytes(&w, 3, ap->bssid, 6);
    if (id == HOSTED_EV_CONNECTED) pb_int(&w, 4, ap->channel);
    else                           pb_int(&w, 4, reason);
    pb_close(&w, d);
    pb_close(&w, m);
    fw_control("RPCEvt", &w);
}

static void __attribute__((unused)) fw_event_station(int id, const uint8_t mac[6])
{
    uint8_t b[64];
    pb_writer_t w;
    size_t m = fw_open(&w, b, sizeof b, HOSTED_EVENT, id, 0);
    pb_bytes(&w, 2, mac, 6);
    pb_int(&w, 3, 1);
    pb_close(&w, m);
    fw_control("RPCEvt", &w);
}

/* WIFI_EVENT_STA_DISCONNECTED: a configuration noted earlier is applied now, and nobody connects. */
static void fw_down(const world_ap_t *ap, int reason)
{
    fw.connected = fw.connecting = false;
    if (fw.new_recvd) {
        strcpy(fw.ssid, fw.new_ssid);
        strcpy(fw.key, fw.new_key);
        fw.new_recvd = false;
    }
    fw_event_link(HOSTED_EV_DISCONNECTED, ap, reason);
}

static void fw_leave(int reason)
{
    if (fw.connected) fw_down(&fw.world[fw.connected_to], reason);
}

/* esp_wifi_connect(): the outcome is an event. */
static void fw_connect(void)
{
    if (fw.connected) return;
    int best = -1;
    for (int i = 0; i < fw.world_n; i++) {
        const world_ap_t *a = &fw.world[i];
        if (strcmp(a->ssid, fw.ssid) == 0 && a->auth >= fw.least_auth && (best < 0 || a->rssi > fw.world[best].rssi))
            best = i;
    }
    fw_event_wifi(43);                  /* WIFI_EVENT_HOME_CHANNEL_CHANGE */
    if (best < 0)                                          fw_down(NULL, 201);
    else if (strcmp(fw.world[best].key, fw.key) != 0)      fw_down(&fw.world[best], 15);
    else {
        fw.connected = true;
        fw.connected_to = best;
        fw.associations[best]++;
        if (fw.new_recvd) {             /* not the one that was asked for, or so it believes */
            strcpy(fw.ssid, fw.new_ssid);
            strcpy(fw.key, fw.new_key);
            fw.new_recvd = false;
            fw_leave(8);
            return;
        }
        fw.connecting = false;
        fw_event_link(HOSTED_EV_CONNECTED, &fw.world[best], 0);
    }
}

/* ---- requests ---------------------------------------------------------------- */

static bool fw_find(const uint8_t *p, size_t n, unsigned field, pb_field_t *out)
{
    pb_reader_t r = pb_reader(p, n);
    pb_field_t  f;
    bool found = false;
    while (pb_next(&r, &f)) if (f.field == field) { *out = f; found = true; }
    return found;
}

static int fw_int(const uint8_t *p, size_t n, unsigned field)
{
    pb_field_t f;
    return fw_find(p, n, field, &f) ? (int)f.num : 0;
}

static void fw_text(const uint8_t *p, size_t n, unsigned field, char *out, size_t cap)
{
    pb_field_t f = { 0 };
    memset(out, 0, cap + 1);
    if (fw_find(p, n, field, &f)) memcpy(out, f.data, f.len < cap ? f.len : cap);
}

static void fw_crash(const char *why)
{
    fw.crashes++;
    fprintf(stderr, "  the firmware would crash: %s\n", why);
}

static void fw_record(pb_writer_t *w, unsigned field, const world_ap_t *a)
{
    size_t r = pb_open(w, field);
    pb_bytes(w, 1, a->bssid, 6);
    pb_bytes(w, 2, a->ssid, strlen(a->ssid) + 1);
    pb_int(w, 3, a->channel);
    pb_int(w, 5, a->rssi);
    pb_int(w, 6, a->auth);
    pb_int(w, 7, 4);
    pb_int(w, 10, 0x17);
    size_t c = pb_open(w, 11);
    pb_bytes(w, 1, "FR", 3);
    pb_int(w, 2, 1);
    pb_int(w, 3, 13);
    pb_close(w, c);
    pb_close(w, pb_open(w, 12));
    pb_int(w, 13, 1);
    pb_close(w, r);
}

static int fw_set_config(const uint8_t *p, size_t n)
{
    pb_field_t cfg, body, f;
    int iface = fw_int(p, n, 1);
    if (!fw_find(p, n, 2, &cfg) || !fw_find(cfg.data, cfg.len, iface ? 1 : 2, &body)) {
        fw_crash("a configuration without its body");
        return 0;
    }
    if (!iface) {
        if (!fw_find(body.data, body.len, 9, &f) || !fw_find(body.data, body.len, 10, &f)) fw_crash("no threshold or pmf_cfg");
        char ssid[33], key[65];
        fw_text(body.data, body.len, 1, ssid, 32);
        fw_text(body.data, body.len, 2, key, 64);
        /* esp_hosted_set_sta_config() */
        bool same = strcmp(ssid, fw.ssid) == 0 && strcmp(key, fw.key) == 0;
        if (!fw.ssid[0]) {
            strcpy(fw.ssid, ssid);
            strcpy(fw.key, key);
        }
        fw.new_recvd = !same;
        fw.connecting = same && fw.connecting;
        strcpy(fw.new_ssid, ssid);
        strcpy(fw.new_key, key);
        if (fw_find(body.data, body.len, 9, &f)) fw.least_auth = fw_int(f.data, f.len, 2);
        return 0;
    }
    if (!(fw.mode & HOSTED_MODE_AP)) return 0x3005;
    if (!fw_find(body.data, body.len, 11, &f)) fw_crash("no pmf_cfg");
    else fw.ap_pmf = fw_int(f.data, f.len, 1) | fw_int(f.data, f.len, 2) << 1;
    fw_text(body.data, body.len, 1, fw.ap_ssid, 32);
    fw_text(body.data, body.len, 2, fw.ap_key, 64);
    fw.ap_channel = fw_int(body.data, body.len, 4);
    fw.ap_auth = fw_int(body.data, body.len, 5);
    fw.ap_max = fw_int(body.data, body.len, 7);
    fw.ap_cipher = fw_int(body.data, body.len, 9);
    return fw.ap_auth && strlen(fw.ap_key) < 8 ? 0x300b : 0;
}

static int fw_scan(const uint8_t *p, size_t n, bool *broken)
{
    pb_field_t cfg, f;
    fw.plain_seen = !fw_int(p, n, 3);
    if (fw_int(p, n, 3) && (!fw_find(p, n, 1, &cfg) || !fw_find(cfg.data, cfg.len, 6, &f) || !fw_find(f.data, f.len, 1, &f)))
        fw_crash("a scan without its times");
    if (!fw.started) return 0x3002;
    fw.found = fw.world_n;
    *broken = fw.break_scans > 0;
    if (*broken) fw.break_scans--;
    else fw_event_scan_done(0);
    return 0;
}

static void fw_answer(const uint8_t *msg, size_t len)
{
    static uint8_t out[HOSTED_CONTROL_MAX];
    int      call = fw_int(msg, len, 2);
    uint32_t uid = (uint32_t)fw_int(msg, len, 3);
    pb_field_t body = { 0 };
    c6_lock();
    if (call < 400) fw.requests[call]++;
    bool known = call > 256 && call < 351 && call != HOSTED_UPDATE_SWITCH && !(call == HOSTED_VERSION && fw.unknown_version);
    bool bare = call == HOSTED_UPDATE_BEGIN || call == HOSTED_UPDATE_END || (call >= HOSTED_WIFI_DEINIT && call <= HOSTED_DISCONNECT) ||
                call == HOSTED_SCAN_COUNT || call == HOSTED_SCAN_CLEAR || call == HOSTED_STATION_AP || call == HOSTED_GET_CHANNEL || call == HOSTED_AP_STATIONS;
    if (known && !fw_find(msg, len, (unsigned)call, &body) && !bare) fw_crash("a request without its body");
    const uint8_t *p = body.data;
    size_t         n = body.len;
    pb_writer_t w;
    if (!known) {
        w = (pb_writer_t){ .buf = out, .cap = sizeof out };
        pb_int(&w, 1, HOSTED_REPLY);
        pb_int(&w, 2, 512);
        pb_int(&w, 3, uid);
        fw_control("RPCRsp", &w);
        c6_unlock();
        return;
    }
    int  rc = 0, resp_field = call == HOSTED_GET_MAC ? 2 : 1;
    bool broken = false, then_connect = false, then_start = false, first_start = false;
    size_t m = fw_open(&w, out, sizeof out, HOSTED_REPLY, call + 256, uid);
    bool radio = call >= HOSTED_WIFI_DEINIT && call < HOSTED_VERSION;
    if (fw.fail_once[call]) {
        rc = fw.fail_once[call];
        fw.fail_once[call] = 0;
    } else if (radio && !fw.init) {
        rc = 0x3001;
    } else switch (call) {
    case HOSTED_GET_MAC: {
        const uint8_t mac[6] = { 0x02, 0xc6, 0, 0, 0, (uint8_t)(0x10 + fw_int(p, n, 1)) };
        if (!fw.init) rc = 0x3001;
        pb_bytes(&w, 1, mac, 6);
        break;
    }
    case HOSTED_SET_MODE:
        if (!fw.init) { rc = 0x3001; break; }
        fw.mode = fw_int(p, n, 1);
        if (!(fw.mode & HOSTED_MODE_AP)) fw.joined_n = 0;
        break;
    case HOSTED_SET_POWER_SAVE: fw.ps = fw_int(p, n, 1); break;
    case HOSTED_WIFI_INIT: {
        pb_field_t cfg;
        if (!fw_find(p, n, 1, &cfg)) { rc = 0x102; break; }
        if (fw_int(cfg.data, cfg.len, 20) != 0x1f2f3f4f) rc = 0x102;
        else fw.init = true;
        if (fw_int(cfg.data, cfg.len, 11)) {
            strcpy(fw.ssid, fw.flash_ssid);
            strcpy(fw.key, fw.flash_key);
        }
        break;
    }
    case HOSTED_WIFI_DEINIT:  if (fw.started) rc = 0x3003; else fw.init = false; break;
    case HOSTED_WIFI_START:   first_start = !fw.started; fw.started = then_start = true; break;
    case HOSTED_WIFI_STOP:    fw_leave(8); fw.started = fw.connecting = false; fw.joined_n = 0; break;
    case HOSTED_CONNECT:
        if (!fw.ssid[0]) rc = 0x300a;
        else if (!fw.started) rc = 0x3002;
        else if (fw.connected && !fw.new_recvd) fw_event_link(HOSTED_EV_CONNECTED, &fw.world[fw.connected_to], 0);
        else then_connect = true;
        break;
    case HOSTED_DISCONNECT:   if (!fw.started) rc = 0x3002; else fw_leave(8); break;
    case HOSTED_SET_CONFIG:   rc = fw_set_config(p, n); break;
    case HOSTED_SCAN_START:   rc = fw_scan(p, n, &broken); break;
    case HOSTED_SCAN_COUNT:   pb_int(&w, 2, fw.found); break;
    case HOSTED_SCAN_RECORDS: {
        int max = fw_int(p, n, 1), k = fw.found < max ? fw.found : max;
        pb_int(&w, 2, k);
        for (int i = 0; i < k; i++) fw_record(&w, 3, &fw.world[i]);
        fw.found = 0;
        break;
    }
    case HOSTED_SCAN_CLEAR:   fw.found = 0; break;
    case HOSTED_STATION_AP:
        if (!fw.connected) rc = 0x300f;
        else fw_record(&w, 2, &fw.world[fw.connected_to]);
        break;
    case HOSTED_GET_CHANNEL:
        pb_int(&w, 2, fw.connected ? fw.world[fw.connected_to].channel : fw.ap_channel);
        break;
    case HOSTED_AP_STATIONS: {
        size_t list = pb_open(&w, 2);
        for (int i = 0; i < 10; i++) {
            static const uint8_t none[6];
            size_t s = pb_open(&w, 1);
            pb_bytes(&w, 1, i < fw.joined_n ? fw.joined[i] : none, 6);
            pb_close(&w, s);
        }
        pb_int(&w, 2, fw.joined_n);
        pb_close(&w, list);
        break;
    }
    case HOSTED_SET_STORAGE:  fw.storage_ram = fw_int(p, n, 1) == 1; break;
    case HOSTED_UPDATE_BEGIN: fw.updating = true; fw.update_bytes = 0; break;
    case HOSTED_UPDATE_WRITE: {
        pb_field_t f = { 0 };
        if (!fw.updating) rc = -1;
        else if (fw_find(p, n, 1, &f)) fw.update_bytes += (unsigned)f.len;
        break;
    }
    case HOSTED_UPDATE_END:   if (!fw.updating) rc = -1; else { fw.updating = false; fw.updates++; } break;
    case HOSTED_VERSION:
        pb_int(&w, 2, fw.version >> 16);
        pb_int(&w, 3, fw.version >> 8 & 0xff);
        pb_int(&w, 4, fw.version & 0xff);
        break;
    default: rc = 0x106; break;
    }
    pb_int(&w, (unsigned)resp_field, rc);
    pb_close(&w, m);
    fw_control("RPCRsp", &w);
    if (broken) fw_event_scan_done(1);
    if (then_start) {
        if (fw.mode & HOSTED_MODE_STA) {
            fw_event_wifi(2);
            if (first_start && !fw.connecting) {        /* its own STA_START */
                fw.connecting = true;
                fw_event_wifi(2);
                if (fw.ssid[0]) then_connect = true;
            }
        }
        if (fw.mode & HOSTED_MODE_AP) fw_event_wifi(12);
    }
    if (then_connect) fw_connect();
    c6_unlock();
}

static void *fw_thread(void *arg)
{
    (void)arg;
    static uint8_t msg[2048];
    for (;;) {
        c6_lock();
        while (fw.q_head == fw.q_tail) pthread_cond_wait(&c6.wake, &c6.m);
        unsigned i = fw.q_head % 8, life = c6.resets;
        size_t   n = fw.queue_len[i];
        memcpy(msg, fw.queue[i], n);
        fw.q_head++;
        int late = 0;
        bool silent = fw.silent > 0 || fw.deaf;
        if (fw.silent) fw.silent--;
        else if (silent) {}
        else if (fw.late_n) { fw.late_n--; late = fw.late_ms; }
        c6_unlock();
        if (late) nanosleep(&(struct timespec){ .tv_sec = late / 1000, .tv_nsec = late % 1000 * 1000000L }, NULL);
        const uint8_t *p;
        size_t         len;
        if (n == 0) return NULL;                    /* the test is over */
        if (hosted_envelope_open(msg, n, &p, &len) != 0) { fw_crash("an envelope it cannot read"); continue; }
        if (!silent && life == c6.resets) fw_answer(p, len);
    }
}

static void fw_queue(const uint8_t *p, size_t n)
{
    if (fw.q_tail - fw.q_head == 8 || n > sizeof fw.queue[0]) { fw_crash("too much at once"); return; }
    if (n) memcpy(fw.queue[fw.q_tail % 8], p, n);
    fw.queue_len[fw.q_tail % 8] = n;
    fw.q_tail++;
    pthread_cond_broadcast(&c6.wake);
}

static void fw_frame(const hosted_frame_t *f)
{
    if (!c6.open) return;                           /* "dropped before the data path is open" */
    if (f->ifc == HOSTED_IF_CONTROL) {
        if (fw.in_len + f->len > sizeof fw.in) { fw_crash("a control message too long"); return; }
        memcpy(fw.in + fw.in_len, f->data, f->len);
        fw.in_len += f->len;
        if (f->flags & HOSTED_MORE_FRAGMENTS) return;
        fw_queue(fw.in, fw.in_len);
        fw.in_len = 0;
    } else if (f->ifc == HOSTED_IF_PRIVATE) {
        fw.configured = f->kind == HOSTED_KIND_EVENT && f->len == HOSTED_CONFIG_LEN && f->data[0] == 0x22;
        fw.marks[0] = f->data[13];
        fw.marks[1] = f->data[16];
    } else if ((f->ifc == HOSTED_IF_STA && fw.connected) || (f->ifc == HOSTED_IF_AP && fw.mode & HOSTED_MODE_AP)) {
        if (fw.on_eth) fw.on_eth(f->ifc, f->data, f->len);
    }
}

static void fw_opened(void)
{
    if (fw.no_hello) return;
    c6_hello();
}

/* The whole chip, reset. The world and the faults stay; what it saved in its flash too. */
static void fw_reset(void)
{
    c6_reset();
    c6_lock();
    fw.init = fw.started = fw.connected = fw.updating = fw.configured = false;
    fw.mode = fw.found = fw.joined_n = 0;
    fw.in_len = 0;
    fw.q_head = fw.q_tail;
    memset(fw.ssid, 0, sizeof fw.ssid);
    memset(fw.key, 0, sizeof fw.key);
    fw.new_recvd = fw.connecting = false;
    fw.storage_ram = false;
    if (!fw.version) fw.version = 0x020302;
    c6.on_frame = fw_frame;
    c6.on_open = fw_opened;
    if (!fw.thread_up) fw.thread_up = pthread_create(&fw.thread, NULL, fw_thread, NULL) == 0;
    c6_unlock();
}

static void fw_end(void)
{
    c6_lock();
    fw_queue(NULL, 0);
    c6_unlock();
    pthread_join(fw.thread, NULL);
}
