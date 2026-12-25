#pragma once

/*
 * A failed multi-block write must not be acknowledged.
 *
 * ESP-IDF's sdmmc_write_sectors_dma (components/sdmmc/sdmmc_cmd.c, 6.1.1) follows a CMD25
 * that failed with CMD13 and then, for a multi-block write, reuses `err` for
 * sdmmc_send_cmd_num_of_written_blocks (CMD55 + ACMD22). When that second command succeeds
 * the function returns ESP_OK for a write that failed, and FatFS believes it. Every command
 * of the card goes through the host's do_transaction (vfs.c), so the fix lives there:
 * remember, per task, the error of a CMD25 and answer the same task's CMD55 with it, without
 * putting anything on the bus. ACMD22 is never sent, so the caller sees the original error.
 *
 * A memo ends at the task's next command other than CMD13 (CMD13 is what ESP-IDF sends in
 * between, once or while it waits for the card), at the CMD55, at its next CMD25, or after
 * SDLW_EXPIRE_MS. Four tasks can hold one at the same time; the oldest is replaced.
 *
 * Pure C, no ESP-IDF: the opcodes are the SD ones (sd_protocol_defs.h MMC_*).
 */

#include <stddef.h>
#include <stdint.h>

#define SDLW_CMD_SEND_STATUS    13u
#define SDLW_CMD_WRITE_MULTIPLE 25u
#define SDLW_CMD_APP_CMD        55u
#define SDLW_SLOTS              4u
#define SDLW_EXPIRE_MS          2000u

typedef struct {
    const void *task;     /* NULL: free */
    int         err;
    uint32_t    at_ms;
} sdlw_slot_t;

typedef struct {
    sdlw_slot_t slot[SDLW_SLOTS];
    uint8_t     next;
} sdlw_t;

static inline sdlw_slot_t *sdlw_find(sdlw_t *w, const void *task)
{
    for (size_t i = 0; i < SDLW_SLOTS; i++)
        if (w->slot[i].task == task) return &w->slot[i];
    return NULL;
}

/* Before a command of `task` reaches the bus. Nonzero: answer with this error and send
 * nothing. */
static inline int sdlw_before(sdlw_t *w, const void *task, uint8_t opcode, uint32_t now_ms)
{
    sdlw_slot_t *s = task ? sdlw_find(w, task) : NULL;
    if (!s) return 0;
    if (now_ms - s->at_ms > SDLW_EXPIRE_MS || opcode == SDLW_CMD_SEND_STATUS) {
        if (opcode != SDLW_CMD_SEND_STATUS) s->task = NULL;
        return 0;
    }
    int err = s->err;
    s->task = NULL;
    return opcode == SDLW_CMD_APP_CMD ? err : 0;
}

/* After a command of `task` went through the host with answer `err`. */
static inline void sdlw_after(sdlw_t *w, const void *task, uint8_t opcode, int err, uint32_t now_ms)
{
    if (!task || opcode != SDLW_CMD_WRITE_MULTIPLE) return;
    sdlw_slot_t *s = sdlw_find(w, task);
    if (!err) {
        if (s) s->task = NULL;
        return;
    }
    if (!s) {
        s = &w->slot[w->next];
        w->next = (uint8_t)((w->next + 1u) % SDLW_SLOTS);
    }
    s->task  = task;
    s->err   = err;
    s->at_ms = now_ms;
}
