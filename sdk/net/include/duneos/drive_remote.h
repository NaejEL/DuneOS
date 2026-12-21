#pragma once

/*
 * The protocol of a drive remote: a phone or a PC page sends a speed and a turn in -1..1
 * as short GET requests, and the app posts them to whatever drives its wheels. Pure: no
 * socket, no allocation, no I/O and no writable static; the caller owns the state, the
 * clock and the random bytes, and decides what to do with the result.
 *
 * A request is a query string:
 *   k=<token>   the per-session token (every request)
 *   c=<client>  1 to 16 characters of [0-9A-Za-z], one per page load (a command)
 *   s=<-1..1>   speed, t=<-1..1> turn, q=<n> a sequence number that only grows (a command)
 *   a=<name>    optionally, one of the app's action names (a command)
 *
 * One client at a time is the driver: its first valid command takes the lease, which any
 * other client can take only after DRIVE_REMOTE_LEASE_MS without a command from the
 * holder. Five wrong tokens within ten seconds lock every request out for ten seconds.
 * The deadman is the caller's: a driver that goes silent is noticed by
 * drive_remote_expired(), and the app posts zero.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define DRIVE_REMOTE_TOKEN_LEN   8
#define DRIVE_REMOTE_TOKEN_BYTES 8      /* random bytes the token is made from */
#define DRIVE_REMOTE_CLIENT_MAX  16
#define DRIVE_REMOTE_LEASE_MS    2000
#define DRIVE_REMOTE_LOCK_TRIES  5
#define DRIVE_REMOTE_LOCK_WINDOW_MS 10000
#define DRIVE_REMOTE_LOCK_MS     10000

/* 32 symbols, none of 0 O 1 I L: a token is DRIVE_REMOTE_TOKEN_LEN of them (40 bits). */
#define DRIVE_REMOTE_ALPHABET "23456789ABCDEFGHJKMNPQRSTUVWXYZr"

typedef struct {
    char     token[DRIVE_REMOTE_TOKEN_LEN + 1];
    bool     have_token;
    bool     has_driver;
    char     driver[DRIVE_REMOTE_CLIENT_MAX + 1];
    uint32_t last_cmd_ms;
    uint32_t seq;
    uint32_t bad_ms[DRIVE_REMOTE_LOCK_TRIES];
    int      bad_n;
    bool     locked;
    uint32_t lock_until_ms;
} drive_remote_t;

void drive_remote_init(drive_remote_t *d);

/* The token of a session, from DRIVE_REMOTE_TOKEN_BYTES caller-supplied random bytes
 * (the low five bits of each choose a symbol). Replaces any token and ends the lease. */
void drive_remote_token_make(drive_remote_t *d, const uint8_t bytes[DRIVE_REMOTE_TOKEN_BYTES]);
const char *drive_remote_token(const drive_remote_t *d);

typedef struct {
    float    speed, turn;
    uint32_t seq;
    char     client[DRIVE_REMOTE_CLIENT_MAX + 1];
} drive_remote_cmd_t;

/* Parses the s, t, q and c of a command query; a is not read here. 0, or 400 for a
 * missing parameter, a value outside -1..1, a number that is not plain decimal (nan,
 * inf, an exponent, trailing characters, an empty value) or a bad client id. */
int drive_remote_parse_cmd(const char *query, drive_remote_cmd_t *out);

typedef struct {
    int         status;      /* 200, 400, 403, 409 or 429 */
    bool        post;        /* post speed and turn to the robot */
    float       speed, turn;
    bool        drv;         /* the asking client holds the lease after this request */
    bool        lease_taken; /* ... and took it with this request */
    int         action;      /* index of the action to run, -1 none (reported once) */
} drive_remote_result_t;

/* A command. Order of the checks: lockout (429), token (403), syntax (400), action name
 * (400), lease (409), sequence (200, nothing posted). A new lease accepts any sequence. */
drive_remote_result_t drive_remote_command(drive_remote_t *d, uint32_t now_ms, const char *query,
                                           const char *const *actions, int n_actions);

/* A status request: lockout (429), token (403), else 200; drv tells whether the client
 * named by c= (optional) holds the lease. It does not renew the lease. */
drive_remote_result_t drive_remote_status(drive_remote_t *d, uint32_t now_ms, const char *query);

/* True once when the driver's lease has run out: the lease is cleared and the caller
 * posts zero. */
bool drive_remote_expired(drive_remote_t *d, uint32_t now_ms);

/* The end of a session: the lease is cleared and the result is a zero post. */
drive_remote_result_t drive_remote_end(drive_remote_t *d);

/* {"actions":["a","b"]} into out. The length, or -1 when it does not fit. */
int drive_remote_actions_json(const char *const *actions, int n_actions, char *out, size_t outsz);
