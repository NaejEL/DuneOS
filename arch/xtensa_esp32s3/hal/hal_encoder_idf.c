/*
 * Quadrature encoder HAL — ESP-IDF PCNT driver: the comparison backend of hal_encoder.c, never in a
 * shipped image (arch.cmake).
 *
 * x4 decoding: all 4 signal edges per quadrature cycle are counted; a detent is
 * DETENT_COUNTS of them (board-declared: 2 on the T-Embed, 4 by default).
 *
 * The counter is never cleared after open (ENC-01). Clearing it in the callback
 * zeroed it wherever the ISR found it — past the watch point under fast motion,
 * or mid-bounce — so zero stopped sitting on a detent rest, and the spring back
 * into the detent then crossed the opposite watch point: a reverse step. The
 * callback now reads the accumulated count and lets enc_decode, whose reference
 * only moves by whole detents, turn it into ±1 callbacks.
 *
 * Every multiple of DETENT_COUNTS in the hardware range must raise an event, or
 * a detent away from zero would never be seen. The S3 unit has exactly five
 * comparators — two thresholds, zero, high and low limit — so the limits are
 * ±2·DETENT_COUNTS and all five are armed. accum_count carries the count across
 * each limit reset, so a limit hit serviced promptly loses nothing. Counts are
 * lost if the ISR is held off (flash writes, the ISR is not IRAM-safe) while the
 * count moves more than DETENT_COUNTS past a limit reset: pcnt_unit_get_count's
 * half-limit compensation (pulse_cnt.c, DIG-683) then skips the pending limit.
 *
 * Edge/level action derivation (CW = +1, AB Gray-code 00→10→11→01→00):
 *   Channel A (A=edge, B=level):
 *     A rises, B=0 → CW  (+): INCREASE × KEEP   ✓
 *     A rises, B=1 → CCW (−): INCREASE × INVERSE ✓
 *     A falls, B=1 → CW  (+): DECREASE × INVERSE ✓
 *     A falls, B=0 → CCW (−): DECREASE × KEEP    ✓
 *   Channel B (B=edge, A=level): symmetric, same action codes.
 */

#include "duneos/hal_encoder.h"

#include "board_config.h"   /* DUNEOS_ENCODER_COUNTS_PER_DETENT; undefined here = silently 4 */

#include "input/enc_decode.h"
#include "input/enc_reconcile.h"

#include "duneos/hal_gpio.h"
#include "hal_gpio_priv.h"
#include "ll_idf.h"

#include "driver/pulse_cnt.h"
#include "esp_attr.h"
#include "esp_sleep.h"
#include "hal/gpio_ll.h"
#include "sdkconfig.h"

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
#include "input/enc_decode_trace.h"
#endif

#include <errno.h>
#include <stdlib.h>

/* Board-declared (bspgen: DUNEOS_ENCODER_COUNTS_PER_DETENT); 4 is the common
 * case and the historical value, kept for a board that declares an encoder
 * without the ratio. */
#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT
#define DETENT_COUNTS DUNEOS_ENCODER_COUNTS_PER_DETENT
#else
static const int s_default_detent = 4;
#define DETENT_COUNTS s_default_detent
#endif

struct duneos_hal_encoder_s {
    pcnt_unit_handle_t    unit;
    pcnt_channel_handle_t chan_a;
    pcnt_channel_handle_t chan_b;
    duneos_hal_encoder_cb_t cb;
    void                   *ctx;
    enc_decode_t            dec;
    int                     pin_a;
    int                     pin_b;
    uint32_t                parked_ab;
    bool                    parked;
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    volatile int32_t        emitted;
#endif
};

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
static duneos_hal_encoder_t *s_trace_enc;
#endif

static bool IRAM_ATTR pcnt_event_cb(pcnt_unit_handle_t unit,
                                    const pcnt_watch_event_data_t *edata,
                                    void *user_ctx)
{
    (void)edata;
    duneos_hal_encoder_t *enc = user_ctx;
    int count;
    if (pcnt_unit_get_count(unit, &count) != ESP_OK) return false;

    int32_t detents = enc_decode_feed(&enc->dec, count);
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    enc->emitted += detents;
#endif
    for (; detents > 0; detents--) enc->cb(1, enc->ctx);
    for (; detents < 0; detents++) enc->cb(-1, enc->ctx);
    /* The consumer yields itself (drv_input_push_event, portYIELD_FROM_ISR). */
    return false;
}

duneos_hal_encoder_t *duneos_hal_encoder_open(const duneos_hal_encoder_config_t *cfg)
{
    if (!cfg || !cfg->cb) { errno = EINVAL; return NULL; }

    duneos_hal_encoder_t *enc = malloc(sizeof(*enc));
    if (!enc) { errno = ENOMEM; return NULL; }
    enc->cb  = cfg->cb;
    enc->ctx = cfg->ctx;
    enc_decode_init(&enc->dec, DETENT_COUNTS, 0);
    enc->pin_a     = cfg->pin_a;
    enc->pin_b     = cfg->pin_b;
    enc->parked_ab = 0;
    enc->parked    = false;
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    enc->emitted = 0;
#endif

    const pcnt_unit_config_t unit_cfg = {
        .high_limit =  DETENT_COUNTS * 2,
        .low_limit  = -DETENT_COUNTS * 2,
        .flags.accum_count = 1,
    };
    if (pcnt_new_unit(&unit_cfg, &enc->unit) != ESP_OK) goto fail_unit;

#ifdef DUNEOS_ENCODER_GLITCH_FILTER_NS
    /* Board-declared contact-bounce rejection (MAGIC-03). Best-effort: a rotary
     * works unfiltered, so a filter the hardware refuses must not kill input —
     * log nothing here (no klog in the HAL), just skip it. */
    const pcnt_glitch_filter_config_t filter = {
        .max_glitch_ns = DUNEOS_ENCODER_GLITCH_FILTER_NS,
    };
    pcnt_unit_set_glitch_filter(enc->unit, &filter);
#endif

    /* Channel A: A is the edge pin, B is the level (direction) pin */
    const pcnt_chan_config_t chan_a_cfg = {
        .edge_gpio_num  = cfg->pin_a,
        .level_gpio_num = cfg->pin_b,
    };
    if (pcnt_new_channel(enc->unit, &chan_a_cfg, &enc->chan_a) != ESP_OK)
        goto fail_chan_a;
    pcnt_channel_set_edge_action(enc->chan_a,
        PCNT_CHANNEL_EDGE_ACTION_INCREASE,
        PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(enc->chan_a,
        PCNT_CHANNEL_LEVEL_ACTION_INVERSE,
        PCNT_CHANNEL_LEVEL_ACTION_KEEP);

    /* Channel B: B is the edge pin, A is the level (direction) pin */
    const pcnt_chan_config_t chan_b_cfg = {
        .edge_gpio_num  = cfg->pin_b,
        .level_gpio_num = cfg->pin_a,
    };
    if (pcnt_new_channel(enc->unit, &chan_b_cfg, &enc->chan_b) != ESP_OK)
        goto fail_chan_b;
    pcnt_channel_set_edge_action(enc->chan_b,
        PCNT_CHANNEL_EDGE_ACTION_INCREASE,
        PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(enc->chan_b,
        PCNT_CHANNEL_LEVEL_ACTION_KEEP,
        PCNT_CHANNEL_LEVEL_ACTION_INVERSE);

    if (pcnt_unit_add_watch_point(enc->unit,  DETENT_COUNTS) != ESP_OK) goto fail_wp;
    if (pcnt_unit_add_watch_point(enc->unit, -DETENT_COUNTS) != ESP_OK) goto fail_wp;
    if (pcnt_unit_add_watch_point(enc->unit, 0) != ESP_OK) goto fail_wp;
    if (pcnt_unit_add_watch_point(enc->unit,  DETENT_COUNTS * 2) != ESP_OK) goto fail_wp;
    if (pcnt_unit_add_watch_point(enc->unit, -DETENT_COUNTS * 2) != ESP_OK) goto fail_wp;

    const pcnt_event_callbacks_t cbs = { .on_reach = pcnt_event_cb };
    pcnt_unit_register_event_callbacks(enc->unit, &cbs, enc);

    pcnt_unit_enable(enc->unit);
    pcnt_unit_clear_count(enc->unit);
    pcnt_unit_start(enc->unit);
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    s_trace_enc = enc;
#endif
    return enc;

fail_wp:
    pcnt_del_channel(enc->chan_b);
fail_chan_b:
    pcnt_del_channel(enc->chan_a);
fail_chan_a:
    pcnt_del_unit(enc->unit);
fail_unit:
    free(enc);
    errno = EIO;
    return NULL;
}

void duneos_hal_encoder_close(duneos_hal_encoder_t *enc)
{
    if (!enc) return;
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    if (s_trace_enc == enc) s_trace_enc = NULL;
#endif
    pcnt_unit_stop(enc->unit);
    pcnt_unit_disable(enc->unit);
    pcnt_del_channel(enc->chan_b);
    pcnt_del_channel(enc->chan_a);
    pcnt_del_unit(enc->unit);
    free(enc);
}

static uint32_t read_levels(const duneos_hal_encoder_t *enc)
{
    return (duneos_hal_gpio_get_level(enc->pin_a) > 0 ? ENC_LEVEL_A : 0u)
         | (duneos_hal_gpio_get_level(enc->pin_b) > 0 ? ENC_LEVEL_B : 0u);
}

/* A line wakes the chip on the level opposite to the one it rests at. */
static int wake_level_for(uint32_t levels, uint32_t line)
{
    return (levels & line) ? 0 : 1;
}

/* The PCNT driver holds an APB frequency lock from pcnt_unit_enable to
 * pcnt_unit_disable, and PCNT is clock-gated in light sleep, so a parked unit
 * is a disabled one. No interrupt is armed on A/B: the wake source is the level
 * alone and the sleep-ready tick reads it back. */
int duneos_hal_encoder_park(duneos_hal_encoder_t *enc)
{
    if (!enc) return -EINVAL;
    if (enc->parked) return 0;

    if (pcnt_unit_stop(enc->unit) != ESP_OK) return -EIO;
    if (pcnt_unit_disable(enc->unit) != ESP_OK) {
        pcnt_unit_start(enc->unit);
        return -EIO;
    }

    enc->parked_ab = read_levels(enc);
    hal_gpio_wakeup_enable(enc->pin_a, wake_level_for(enc->parked_ab, ENC_LEVEL_A));
    hal_gpio_wakeup_enable(enc->pin_b, wake_level_for(enc->parked_ab, ENC_LEVEL_B));
    esp_sleep_enable_gpio_wakeup();
    enc->parked = true;
    return 0;
}

void duneos_hal_encoder_resume(duneos_hal_encoder_t *enc)
{
    if (!enc || !enc->parked) return;

    hal_gpio_wakeup_disable(enc->pin_a);
    hal_gpio_wakeup_disable(enc->pin_b);

    enc_reconcile(&enc->dec, enc->parked_ab, read_levels(enc), 0);
    pcnt_unit_enable(enc->unit);
    pcnt_unit_clear_count(enc->unit);
    pcnt_unit_start(enc->unit);
    enc->parked = false;
}

bool duneos_hal_encoder_wake_active(const duneos_hal_encoder_t *enc)
{
    return enc && enc->parked && read_levels(enc) != enc->parked_ab;
}

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
/* Task context only: the GPIO and PCNT getters below take spinlocks. Pull-up
 * state is reported because pcnt_new_channel enables the inputs without
 * touching the pulls, while the GPIO fallback sets pull-ups (spec candidate 2). */
int enc_trace_read(enc_trace_t *out)
{
    duneos_hal_encoder_t *enc = s_trace_enc;
    if (!enc) return -ENODEV;

    int count;
    if (pcnt_unit_get_count(enc->unit, &count) != ESP_OK) return -EIO;

    gpio_io_config_t io_a = { 0 }, io_b = { 0 };
    gpio_ll_get_io_config(GPIO_LL_GET_HW(0), (uint32_t)enc->pin_a, &io_a);
    gpio_ll_get_io_config(GPIO_LL_GET_HW(0), (uint32_t)enc->pin_b, &io_b);

    out->raw        = count;
    out->emitted    = enc->emitted;
    out->per_detent = DETENT_COUNTS;
    out->level_a    = (uint8_t)duneos_hal_gpio_get_level(enc->pin_a);
    out->level_b    = (uint8_t)duneos_hal_gpio_get_level(enc->pin_b);
    out->pullup_a   = io_a.pu;
    out->pullup_b   = io_b.pu;
    return 0;
}
#endif

/* Tells the probe which backend is linked. */
__attribute__((weak)) const char duneos_hal_periph_idf_marker = 1;
