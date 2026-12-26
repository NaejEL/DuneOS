#pragma once

/*
 * bala_safe — the one thing it does, pure: if an M5Bala base answers, zero its motors.
 * The base keeps its last motor command when nobody talks to it, across a reset of the
 * ESP32, so a reset in the middle of a run would leave the wheels turning. This runs at
 * boot, before the launcher.
 */

typedef struct {
    void *ctx;
    int  (*present)(void *ctx);            /* 0 when the base answers a read, else -errno */
    int  (*stop)(void *ctx);               /* zero both motors: 0, or -errno */
    void (*pause_ms)(void *ctx, unsigned ms);
    void (*log)(void *ctx, const char *line);
} bala_safe_ops_t;

/* The ops over an open /dev/i2c-N fd and the M5Bala protocol. */
typedef void (*bala_safe_log_fn)(const char *line);
int bala_safe_run_fd(int fd, bala_safe_log_fn log);

/* 0 in every case but a base that answers and cannot be zeroed (1). The probe is tried
 * BALA_SAFE_PROBES times, BALA_SAFE_PAUSE_MS apart: a bus that is not up yet at boot must not
 * leave a base turning. When no probe answers the zero is written anyway: a write that is
 * acknowledged is a base (logged as zeroed), one that is not is no base (silent, 0). */
#define BALA_SAFE_PROBES    4
#define BALA_SAFE_PAUSE_MS  150
int bala_safe_run(const bala_safe_ops_t *ops);

/* Opens and closes the board's LED strip node, which blanks it: 0, or -errno. */
typedef int (*bala_safe_blank_fn)(void);

/* The base first (skipped for fd < 0), then the strip: after a warm reset the bars keep their
 * last frame, and a balancing light on a robot that is not running says the wrong thing. A strip
 * that is missing or busy is ignored and logged once. `blank` may be NULL (a board with no
 * bars). Returns what bala_safe_run_fd returns. */
int bala_safe_run_blank(int fd, bala_safe_log_fn log, bala_safe_blank_fn blank);
