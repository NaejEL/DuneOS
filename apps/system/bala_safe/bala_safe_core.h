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
    void (*log)(void *ctx, const char *line);
} bala_safe_ops_t;

/* The ops over an open /dev/i2c-N fd and the M5Bala protocol. */
typedef void (*bala_safe_log_fn)(const char *line);
int bala_safe_run_fd(int fd, bala_safe_log_fn log);

/* 0 in every case but a base that answers and cannot be zeroed (1). With no base it
 * probes once and writes nothing. */
int bala_safe_run(const bala_safe_ops_t *ops);
