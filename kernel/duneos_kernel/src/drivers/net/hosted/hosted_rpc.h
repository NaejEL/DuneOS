#pragma once
/*
 * hosted_rpc.h — the control messages of the companion's firmware that duneos/hal_wifi.h and the
 * firmware update need. The numbers of the messages and of their fields are those of Espressif's
 * esp_hosted_rpc.proto (Apache-2.0), unchanged from 2.3.2 to 2.11.7. A request is answered by one
 * reply with the same `uid`; events come on their own.
 *
 * The firmware trusts a request: it reads some nested messages without looking whether they are
 * there. What is built here always has them, as in Espressif's own host.
 */
#include "pb.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A reply has the request's number plus 256. */
typedef enum {
    HOSTED_GET_MAC        = 257,    /* num: 0 station, 1 access point */
    HOSTED_SET_MODE       = 260,    /* num: hosted_mode_t */
    HOSTED_SET_POWER_SAVE = 270,    /* num: 0 none, 1 and 2 modem sleep */
    HOSTED_UPDATE_SWITCH  = 266,    /* from 2.6.0 */
    HOSTED_UPDATE_BEGIN   = 272,
    HOSTED_UPDATE_WRITE   = 273,    /* hosted_body_update */
    HOSTED_UPDATE_END     = 274,
    HOSTED_WIFI_INIT      = 278,    /* hosted_body_init */
    HOSTED_WIFI_DEINIT    = 279,
    HOSTED_WIFI_START     = 280,
    HOSTED_WIFI_STOP      = 281,
    HOSTED_CONNECT        = 282,
    HOSTED_DISCONNECT     = 283,
    HOSTED_SET_CONFIG     = 284,    /* hosted_body_station, hosted_body_ap */
    HOSTED_SCAN_START     = 286,    /* hosted_body_scan */
    HOSTED_SCAN_COUNT     = 288,
    HOSTED_SCAN_RECORDS   = 289,    /* num: at most so many */
    HOSTED_SCAN_CLEAR     = 290,
    HOSTED_STATION_AP     = 294,
    HOSTED_GET_CHANNEL    = 302,
    HOSTED_AP_STATIONS    = 311,
    HOSTED_SET_STORAGE    = 313,    /* num: 1 in RAM only */
    HOSTED_VERSION        = 350,
} hosted_call_t;

typedef enum { HOSTED_MODE_STA = 1, HOSTED_MODE_AP = 2, HOSTED_MODE_APSTA = 3 } hosted_mode_t;

typedef enum {
    HOSTED_EV_AP_JOINED    = 771,
    HOSTED_EV_AP_LEFT      = 772,
    HOSTED_EV_WIFI         = 773,   /* started, stopped and the like: no more than a number */
    HOSTED_EV_SCAN_DONE    = 774,
    HOSTED_EV_CONNECTED    = 775,
    HOSTED_EV_DISCONNECTED = 776,
} hosted_event_id_t;

typedef struct {
    uint16_t call;                                  /* hosted_call_t */
    int32_t  num;                                   /* the one argument of a call with no body */
    void   (*body)(pb_writer_t *w, const void *arg);
    const void *arg;
} hosted_request_t;

/* The message for `uid`, its length, or 0 when it does not fit. */
size_t hosted_request_encode(uint8_t *buf, size_t cap, uint32_t uid, const hosted_request_t *rq);

/* ---- bodies -------------------------------------------------------------------- */

void hosted_body_init(pb_writer_t *w, const void *none);

typedef struct {
    const char *ssid, *key;     /* at most 32 and 63 characters */
    uint8_t     least_auth;     /* the companion's number: no network with less */
} hosted_station_t;
void hosted_body_station(pb_writer_t *w, const void *station);

typedef struct {
    const char *ssid, *key;
    uint8_t     channel, auth, cipher, stations;
    bool        pmf_capable, pmf_required;
} hosted_ap_config_t;
void hosted_body_ap(pb_writer_t *w, const void *ap);

typedef struct {
    bool plain;                 /* the companion's own defaults; the rest is not read */
    bool hidden, passive;
} hosted_scan_t;
void hosted_body_scan(pb_writer_t *w, const void *scan);

typedef struct {
    const void *data;
    size_t      len;
} hosted_blob_t;
void hosted_body_update(pb_writer_t *w, const void *blob);

/* ---- what comes back ------------------------------------------------------------ */

typedef enum { HOSTED_REQUEST = 1, HOSTED_REPLY = 2, HOSTED_EVENT = 3 } hosted_msg_kind_t;

typedef struct {
    uint8_t        kind;
    uint16_t       id;          /* a reply: the call's number; 0: the firmware does not know it */
    uint32_t       uid;
    const uint8_t *body;
    size_t         len;
} hosted_msg_t;

/* 0 or -EBADMSG. The body points into `p`. */
int hosted_msg_open(const uint8_t *p, size_t n, hosted_msg_t *out);

/* What the companion says of the call: 0 or -errno; -ENOTSUP when it does not know it, -EBADMSG for a
 * damaged body. */
int hosted_reply_status(const hosted_msg_t *m);
/* An integer field of the body, 0 when it is not there: protobuf leaves zeros out. */
int64_t hosted_reply_int(const hosted_msg_t *m, unsigned field);
int hosted_reply_mac(const hosted_msg_t *m, uint8_t mac[6]);

typedef struct {
    char    ssid[33];
    uint8_t bssid[6];
    int8_t  rssi;
    uint8_t channel, auth;
} hosted_ap_t;
/* The access points of HOSTED_SCAN_RECORDS or the one of HOSTED_STATION_AP; how many, at most max. */
int hosted_reply_aps(const hosted_msg_t *m, hosted_ap_t *out, int max);
int hosted_reply_stations(const hosted_msg_t *m, uint8_t (*macs)[6], int max);

typedef struct {
    uint8_t  mac[6];            /* the station that joined or left */
    uint32_t status;            /* of a scan: 0 done, 1 broken off */
    uint32_t reason;            /* of a disconnection: 802.11's, and Espressif's above 200 */
    int32_t  wifi;              /* of HOSTED_EV_WIFI: Espressif's number */
} hosted_event_t;
int hosted_event_parse(const hosted_msg_t *m, hosted_event_t *out);
