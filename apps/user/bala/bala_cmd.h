#pragma once

/*
 * Command arbitration: several sources (the local buttons, a remote link) post a speed
 * and a turn in -1..1 and the freshest live one drives the robot. A source silent for
 * longer than the timeout contributes nothing, and a trick it started is aborted.
 *
 * This module has no way to change the "motors enabled" flag and must not gain one:
 * enabling is a person at the device (test_bala_cmd greps this header).
 */

#include <stdbool.h>
#include <stdint.h>

#include "bala_trick.h"
#include "duneos/control.h"

typedef enum { BALA_SRC_LOCAL = 0, BALA_SRC_REMOTE, BALA_SRC_COUNT } bala_src_t;

#define BALA_CMD_TIMEOUT_MS 300
#define BALA_CMD_SLEW_PER_S 10.0f

typedef struct {
    float    speed, turn;
    uint32_t t_ms;
    bool     live;
} bala_post_t;

typedef struct {
    uint32_t        timeout_ms;
    bala_post_t     post[BALA_SRC_COUNT];
    int             newest;           /* index of the source that posted last, -1 none */
    bala_trick_id_t pending;
    bala_src_t      pending_src;
    bool            owned;            /* a trick started by pending_src is running */
    bala_src_t      owner;
    ctl_slew_t      speed_slew, turn_slew;
} bala_cmd_t;

void bala_cmd_init(bala_cmd_t *c, uint32_t timeout_ms);

/* Inputs are clamped to -1..1. */
void bala_cmd_post(bala_cmd_t *c, bala_src_t src, float speed, float turn, uint32_t now_ms);
void bala_cmd_trick(bala_cmd_t *c, bala_src_t src, bala_trick_id_t id, uint32_t now_ms);

/* The slewed speed and turn to feed the controller this period. */
void bala_cmd_step(bala_cmd_t *c, uint32_t now_ms, float dt, float *speed, float *turn);

/* A trick request waiting to be started: its id, and NONE once taken. The caller tells
 * back whether it started (bala_cmd_trick_started) so the owner is known. */
bala_trick_id_t bala_cmd_take_trick(bala_cmd_t *c);
void bala_cmd_trick_started(bala_cmd_t *c);

/* True once when the source that started the running trick has gone silent. */
bool bala_cmd_trick_orphaned(bala_cmd_t *c, uint32_t now_ms);

/* The trick ended or was aborted from elsewhere. */
void bala_cmd_trick_done(bala_cmd_t *c);
