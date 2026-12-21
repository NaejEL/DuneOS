#pragma once

/*
 * The web remote of bala: the state machine (off, waiting for a network address,
 * listening, a driver connected), the four request handlers and the pure formatters
 * behind them. Everything the outside world provides (the listener, the interface list,
 * entropy, the clock, the command path, the log) comes through bala_remote_ops_t, so the
 * whole of it runs on a fake clock in the host tests; bala_remote_net.c is the device glue.
 *
 * The remote reaches the robot through ops->post and ops->trick, both of them the
 * BALA_SRC_REMOTE source of the arbitration. It has no way to enable or disable the
 * motors: a person at the device does that, and nothing in this unit names that flag.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bala_run.h"
#include "duneos/drive_remote.h"
#include "duneos/httpd.h"

#define BALA_REMOTE_RETRY_MS  2000
#define BALA_REMOTE_ADDR_POLL_MS 1000
#define BALA_REMOTE_ADDR_MAX  2
#define BALA_REMOTE_URL_MAX   48
#define BALA_REMOTE_BODY_MAX  256
#define BALA_REMOTE_PATH_MAX  48
#define BALA_REMOTE_ACTIONS   7
/* The wire names of bala_remote_actions, as the /a answer (the host test checks they agree). */
#define BALA_REMOTE_ACTIONS_JSON \
    "{\"actions\":[\"r90\",\"l90\",\"r180\",\"l180\",\"spin\",\"fwd\",\"back\"]}"

/* An IPv4 address of an interface, a.b.c.d as (a << 24 | b << 16 | c << 8 | d). */
typedef struct {
    uint32_t addr;
} bala_net_addr_t;

typedef struct {
    int  count;
    char url[BALA_REMOTE_ADDR_MAX][BALA_REMOTE_URL_MAX];
} bala_remote_urls_t;

/* The URLs to show for a list of interface addresses: every one that is not loopback and
 * not 0.0.0.0, in the given order, as `http://a.b.c.d[:port]/?k=<token>` (no port part for
 * 80). The count of URLs, 0 meaning "waiting for a network". */
int bala_remote_urls(const bala_net_addr_t *addrs, int n, uint16_t port, const char *token,
                     bala_remote_urls_t *out);

/* Tricks by their wire name: r90 l90 r180 l180 spin fwd back. */
extern const char *const bala_remote_actions[BALA_REMOTE_ACTIONS];
bala_trick_id_t bala_remote_trick_id(const char *name);
const char *bala_remote_trick_name(bala_trick_id_t id);
const char *bala_remote_why(bala_trick_reason_t r);

typedef struct {
    bala_mode_t         mode;
    bool                motors;
    float               tilt, trim, heading;    /* degrees */
    float               speed, turn;            /* the applied command, -1..1 */
    bala_trick_id_t     trick;
    bala_trick_reason_t why;
    int                 bat;                    /* percent, -1 when unknown */
} bala_remote_status_t;

/* The status as one JSON object into out: mode motors tilt trim heading speed turn trick
 * why bat drv seq. The length, or -ENOSPC. At most BALA_REMOTE_BODY_MAX bytes. */
int bala_remote_status_json(const bala_remote_status_t *st, bool drv, uint32_t seq, char *out,
                            size_t outsz);

typedef enum {
    BALA_REMOTE_OFF = 0,
    BALA_REMOTE_WAIT,
    BALA_REMOTE_LISTEN,
    BALA_REMOTE_DRIVE,
} bala_remote_state_t;

typedef struct {
    void *ctx;
    uint32_t (*now_ms)(void *ctx);
    int      (*listen)(void *ctx, uint16_t port);                  /* 0 or -errno */
    void     (*unlisten)(void *ctx);
    int      (*addrs)(void *ctx, bala_net_addr_t *out, int max);   /* the count, or -errno */
    int      (*entropy)(void *ctx, uint8_t *buf, size_t n);        /* 0 or -errno */
    void     (*post)(void *ctx, float speed, float turn);          /* BALA_SRC_REMOTE */
    void     (*trick)(void *ctx, bala_trick_id_t id);              /* BALA_SRC_REMOTE */
    void     (*log)(void *ctx, const char *line);                  /* the klog: never the token */
    void     (*out)(void *ctx, const char *line);                  /* stdout: the URL and token */
} bala_remote_ops_t;

typedef struct {
    const bala_remote_ops_t *ops;
    bool                enabled;
    uint16_t            port;
    bala_remote_state_t state;
    drive_remote_t      dr;
    bala_remote_urls_t  urls;
    bool                retry_pending;
    uint32_t            retry_at_ms;
    int                 err;            /* the last listen error, as a positive errno; 0 none */
    int                 err_said;       /* the error last written to stdout, 0 none */
    bool                err_logged;
    bool                addr_polled;
    uint32_t            addr_at_ms;
    bool                no_entropy;
    uint32_t            cmds, rej;
    uint32_t            lost_ms;        /* when the last driver was lost, 0 never */
    bala_remote_status_t st;
    char                page_path[BALA_REMOTE_PATH_MAX];
    char                body[BALA_REMOTE_BODY_MAX];
} bala_remote_t;

void bala_remote_init(bala_remote_t *r, const bala_remote_ops_t *ops, uint16_t port);

/* Where the page file is; "" when it is not installed (the `/` route then answers 404). */
void bala_remote_set_page(bala_remote_t *r, const char *path);

/* Turns the remote on (draws a new token; off again with `no entropy` when none is
 * available) or off (`reason` goes to the log line). */
void bala_remote_switch(bala_remote_t *r, bool on, const char *reason);

/* Once per main-loop iteration, after the service call: follows the network, retries the
 * listener, notices a driver gone silent. */
void bala_remote_tick(bala_remote_t *r);

/* The process is ending: posts zero and logs `remote off (reason)` if the remote was on. */
static inline void bala_remote_shutdown(bala_remote_t *r, const char *reason)
{
    bala_remote_switch(r, false, reason);
}

void bala_remote_set_status(bala_remote_t *r, const bala_run_snap_t *s, int bat_pct);

/* 0 off, 1 wait, 2 on, 3 drive: the telemetry codes. */
static inline int bala_remote_code(const bala_remote_t *r)
{
    return (int)r->state;
}

/* The text of the interface's remote row: a state, an error, or the URL with its token. */
const char *bala_remote_row(const bala_remote_t *r, char *buf, size_t n);

/* The handlers of the four routes; ctx is the bala_remote_t. */
void bala_remote_h_page(const httpd_request_t *req, httpd_response_t *resp, void *ctx);
void bala_remote_h_cmd(const httpd_request_t *req, httpd_response_t *resp, void *ctx);
void bala_remote_h_status(const httpd_request_t *req, httpd_response_t *resp, void *ctx);
void bala_remote_h_actions(const httpd_request_t *req, httpd_response_t *resp, void *ctx);
