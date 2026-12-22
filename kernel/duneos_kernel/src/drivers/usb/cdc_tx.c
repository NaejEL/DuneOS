#include "cdc_tx.h"

/* The lock is held, so the free space only grows: once it covers the line the queue
 * cannot take it in part, and a line is never cut mid-way. */
static bool wait_for_room(const duneos_cdc_tx_ops_t *ops, void *ctx, size_t n, uint32_t stall_ms)
{
    size_t seen = ops->space(ctx);
    uint32_t last = ops->now_ms(ctx);
    while (seen < n) {
        ops->flush(ctx);
        if (!ops->dtr(ctx) || (uint32_t)(ops->now_ms(ctx) - last) >= stall_ms) return false;
        ops->yield(ctx);
        size_t now = ops->space(ctx);
        if (now > seen) last = ops->now_ms(ctx);
        seen = now;
    }
    return true;
}

/* With no host terminal (DTR low) nothing drains the FIFO, so the data is queued
 * once and never waited for. With one, the wait ends only after stall_ms without
 * a single byte accepted: a host that keeps reading keeps the write going. */
static void send_locked(const duneos_cdc_tx_ops_t *ops, void *ctx,
                        const uint8_t *p, size_t n, uint32_t stall_ms, bool whole)
{
    int tok = ops->section_enter(ctx);
    uint32_t last = ops->now_ms(ctx);

    if (whole && !wait_for_room(ops, ctx, n, stall_ms)) n = 0;

    while (n > 0) {
        size_t took = ops->queue(ctx, p, n);
        ops->flush(ctx);
        if (took > 0) {
            p += took;
            n -= took;
            last = ops->now_ms(ctx);
            ops->section_progress(ctx, tok);
            continue;
        }
        if (!ops->dtr(ctx)) break;
        if ((uint32_t)(ops->now_ms(ctx) - last) >= stall_ms) break;
        ops->yield(ctx);
    }
    ops->section_leave(ctx, tok);
}

void duneos_cdc_tx_write(const duneos_cdc_tx_ops_t *ops, void *ctx,
                         const void *src, size_t size)
{
    if (size == 0) return;
    if (!ops->lock(ctx, CDC_SEND_LOCK_FOREVER)) return;
    send_locked(ops, ctx, (const uint8_t *)src, size, CDC_SEND_STALL_MS, false);
    ops->unlock(ctx);
}

void duneos_cdc_tx_log(const duneos_cdc_tx_ops_t *ops, void *ctx,
                       const void *src, size_t size)
{
    if (size == 0) return;
    if (!ops->lock(ctx, CDC_SEND_LOG_LOCK_MS)) return;
    send_locked(ops, ctx, (const uint8_t *)src, size, CDC_SEND_LOG_STALL_MS, true);
    ops->unlock(ctx);
}
