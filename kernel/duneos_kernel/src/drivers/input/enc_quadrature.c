/*
 * Quadrature rotary encoder kernel driver — thin shim over duneos_hal_encoder.
 *
 * Delegates all hardware decoding to duneos_hal_encoder_open().  The HAL
 * provides either a PCNT ISR-driven backend (Xtensa ESP32-S3) or the GPIO
 * polling fallback for other architectures.
 *
 * Board defines required (board_config.h):
 *   DUNEOS_ENCODER_A_PIN  — GPIO for channel A
 *   DUNEOS_ENCODER_B_PIN  — GPIO for channel B
 */

#include "duneos/hal_encoder.h"
#include "duneos/input_ioctl.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "drv_input_priv.h"
#include "board_config.h"
#include "sdkconfig.h"

#include <errno.h>
#include <stdbool.h>

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
#include "enc_decode_trace.h"
#include "duneos/osal.h"
#include <stdbool.h>
#endif

static const char *TAG = "duneos/enc_quadrature";

static void enc_event_cb(int delta, void *ctx)
{
    (void)ctx;
    input_event_t ev = {
        .time_ms = (uint32_t)(duneos_hal_monotonic_us() / 1000),
        .type    = INPUT_EV_REL,
        .code    = REL_WHEEL,
        .value   = delta,
    };
    drv_input_push_event(&ev);
}

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
#define TRACE_POLL_MS     20
/* A window closes this long after the last count change: longer than the pause
 * between two detents of a slow turn, so the tester ends a window by letting go
 * for two seconds. */
#define TRACE_IDLE_MS     1500
#define TRACE_STACK_BYTES 3072

static void enc_trace_task(void *arg)
{
    (void)arg;
    enc_trace_t base, prev, now;
    if (enc_trace_read(&base) != 0) {
        klog_w(TAG, "encoder trace: backend has no trace");
        osal_task_delete(NULL);
    }
    prev = base;
    uint32_t drops_base = drv_input_dropped_events();
    int      idle_ms    = 0;
    bool     moving     = false;

    for (;;) {
        osal_delay_ms(TRACE_POLL_MS);
        if (enc_trace_read(&now) != 0) continue;
        if (now.raw != prev.raw) {
            moving  = true;
            idle_ms = 0;
        } else if (moving && (idle_ms += TRACE_POLL_MS) >= TRACE_IDLE_MS) {
            uint32_t drops = drv_input_dropped_events();
            klog_w(TAG, "window raw=%+ld emitted=%+ld D=%ld drops=%lu "
                        "idle A=%u B=%u pullup A=%u B=%u",
                   (long)(now.raw - base.raw), (long)(now.emitted - base.emitted),
                   (long)now.per_detent, (unsigned long)(drops - drops_base),
                   now.level_a, now.level_b, now.pullup_a, now.pullup_b);
            base       = now;
            drops_base = drops;
            moving     = false;
        }
        prev = now;
    }
}
#endif

static duneos_hal_encoder_t *s_enc;

void enc_quadrature_init(void)
{
    const duneos_hal_encoder_config_t cfg = {
        .pin_a = DUNEOS_ENCODER_A_PIN,
        .pin_b = DUNEOS_ENCODER_B_PIN,
        .cb    = enc_event_cb,
        .ctx   = NULL,
    };
    duneos_hal_encoder_t *enc = duneos_hal_encoder_open(&cfg);
    if (!enc) {
        klog_e(TAG, "encoder open failed");
        return;
    }
    s_enc = enc;
    klog_i(TAG, "encoder A=%d B=%d ready", DUNEOS_ENCODER_A_PIN, DUNEOS_ENCODER_B_PIN);
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    const osal_task_config_t trace_cfg = {
        .name       = "enc_trace",
        .func       = enc_trace_task,
        .stack_size = TRACE_STACK_BYTES,
        .priority   = 1,
        .core_id    = OSAL_CORE_ANY,
    };
    if (osal_task_create(&trace_cfg, NULL) != 0)
        klog_e(TAG, "encoder trace task not started");
#endif
}

/* Sleep-ready (INPUT-ISR-01): park the counter and arm A/B as wake lines, then
 * re-seat the decoder and count again. The handle is never closed. */
void enc_sleep_enter(void)
{
    if (!s_enc)
        return;
    int rc = duneos_hal_encoder_park(s_enc);
    if (rc != 0 && rc != -ENOTSUP)
        klog_w(TAG, "encoder park failed: %d", rc);
}

void enc_sleep_leave(void)
{
    if (s_enc)
        duneos_hal_encoder_resume(s_enc);
}

bool enc_wake_active(void)
{
    return s_enc && duneos_hal_encoder_wake_active(s_enc);
}
