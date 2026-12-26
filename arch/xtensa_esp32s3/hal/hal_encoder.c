/*
 * Quadrature encoder HAL — duneos/hal_encoder.h on the pulse counter's register layer
 * (hal/pcnt_ll.h), not on ESP-IDF's esp_driver_pcnt (ADR 085). The counting is ll_pcnt_enc.h; this
 * file holds what needs the SDK: the clock gate, the pads and the interrupt.
 *
 * Strong-symbol implementation: the linker prefers this over the GPIO polling
 * fallback in hal_encoder_fallback.c (which uses __attribute__((weak))).
 *
 * The position is never cleared after open (ENC-01). Clearing it in the callback zeroed it wherever
 * the interrupt found it, so zero stopped sitting on a detent rest and the spring back into the
 * detent gave a reverse step. The handler reads the accumulated count and lets enc_decode, whose
 * reference only moves by whole detents, turn it into +/-1 callbacks.
 *
 * The handler is in flash and not registered for IRAM: while a flash write stops the cache it waits,
 * then delivers every detent at once (ll_pcnt_enc.h says why none is lost).
 */

#include "duneos/hal_encoder.h"

#include "board_config.h"   /* DUNEOS_ENCODER_COUNTS_PER_DETENT; undefined here = silently 4 */

#include "input/enc_decode.h"
#include "input/enc_reconcile.h"

#include "duneos/hal_gpio.h"
#include "duneos/osal.h"
#include "hal_gpio_priv.h"
#include "ll_idf.h"
#include "ll_pcnt_enc.h"

#include "esp_sleep.h"
#include "hal/gpio_ll.h"
#include "hal/pcnt_periph.h"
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
#define DETENT_COUNTS 4
#endif

#define ENC_GROUP        0
#define ENC_PCNT         PCNT_LL_GET_HW(ENC_GROUP)
#define NANOS_PER_MICRO  1000u
#define MILLION          1000000u

struct duneos_hal_encoder_s {
    ll_enc_t                count;
    duneos_hal_encoder_cb_t cb;
    void                   *ctx;
    enc_decode_t            dec;
    intr_handle_t           intr;
    int                     pin_a;
    int                     pin_b;
    uint32_t                parked_ab;
    bool                    parked;
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    volatile int32_t        emitted;
#endif
};

static duneos_hal_encoder_t *s_enc;
static osal_spinlock_t       s_lock = OSAL_SPINLOCK_INIT;

static void enc_isr(void *arg)
{
    duneos_hal_encoder_t *enc = arg;
    int32_t position;

    osal_critical_enter_isr(&s_lock);
    bool mine = ll_enc_isr(ENC_PCNT, &enc->count, &position);
    osal_critical_exit_isr(&s_lock);
    if (!mine)
        return;

    int32_t detents = enc_decode_feed(&enc->dec, position);
#ifdef CONFIG_DUNEOS_ENCODER_TRACE
    enc->emitted += detents;
#endif
    /* The consumer yields itself (drv_input_push_event). */
    for (; detents > 0; detents--) enc->cb(1, enc->ctx);
    for (; detents < 0; detents++) enc->cb(-1, enc->ctx);
}

static void count_start(duneos_hal_encoder_t *enc)
{
    osal_critical_enter(&s_lock);
    ll_enc_start(ENC_PCNT, &enc->count);
    osal_critical_exit(&s_lock);
}

static void count_stop(void)
{
    osal_critical_enter(&s_lock);
    ll_enc_stop(ENC_PCNT);
    osal_critical_exit(&s_lock);
}

/* The pulls are left as they are: the lines carry their own pull-ups. */
static void lines_connect(int pin_a, int pin_b, bool connect)
{
    static const uint8_t units[] = { LL_ENC_UNIT_EVENTS, LL_ENC_UNIT_POSITION };
    gpio_dev_t *g = GPIO_LL_GET_HW(0);
    if (connect) {
        ll_pad_func_sel(g, (uint8_t)pin_a, PIN_FUNC_GPIO);
        ll_pad_func_sel(g, (uint8_t)pin_b, PIN_FUNC_GPIO);
        gpio_ll_input_enable(g, (uint32_t)pin_a);
        gpio_ll_input_enable(g, (uint32_t)pin_b);
    }
    int a = connect ? pin_a : GPIO_MATRIX_CONST_ONE_INPUT;
    int b = connect ? pin_b : GPIO_MATRIX_CONST_ONE_INPUT;
    for (unsigned i = 0; i < sizeof(units); i++) {
        const __auto_type u = &soc_pcnt_signals[ENC_GROUP].units[units[i]];
        ll_pad_matrix_in(a, (uint32_t)u->channels[LL_ENC_CHAN_A].pulse_sig_id_matrix);
        ll_pad_matrix_in(b, (uint32_t)u->channels[LL_ENC_CHAN_A].ctl_sig_id_matrix);
        ll_pad_matrix_in(b, (uint32_t)u->channels[LL_ENC_CHAN_B].pulse_sig_id_matrix);
        ll_pad_matrix_in(a, (uint32_t)u->channels[LL_ENC_CHAN_B].ctl_sig_id_matrix);
    }
}

static uint32_t filter_ticks(void)
{
#ifdef DUNEOS_ENCODER_GLITCH_FILTER_NS
    /* Board-declared contact-bounce rejection (MAGIC-03). A rotary works unfiltered, so a width
     * the hardware cannot do is skipped by ll_enc_setup rather than refused. */
    return ll_clk_src_hz(PCNT_CLK_SRC_DEFAULT, false) / MILLION * DUNEOS_ENCODER_GLITCH_FILTER_NS / NANOS_PER_MICRO;
#else
    return 0;
#endif
}

duneos_hal_encoder_t *duneos_hal_encoder_open(const duneos_hal_encoder_config_t *cfg)
{
    if (!cfg || !cfg->cb) { errno = EINVAL; return NULL; }
    if (s_enc) { errno = EIO; return NULL; }

    duneos_hal_encoder_t *enc = calloc(1, sizeof(*enc));
    if (!enc) { errno = ENOMEM; return NULL; }
    enc->cb    = cfg->cb;
    enc->ctx   = cfg->ctx;
    enc->pin_a = cfg->pin_a;
    enc->pin_b = cfg->pin_b;
    enc_decode_init(&enc->dec, DETENT_COUNTS, 0);

    if (!ll_clk_src_enable(PCNT_CLK_SRC_DEFAULT)) goto fail_mem;
    LL_PERIPH_ATOMIC() {
        pcnt_ll_enable_bus_clock(ENC_GROUP, true);
        pcnt_ll_reset_register(ENC_GROUP);
        pcnt_ll_set_clock_source(ENC_PCNT, PCNT_CLK_SRC_DEFAULT);
    }
    pcnt_ll_enable_intr(ENC_PCNT, UINT32_MAX, false);
    pcnt_ll_clear_intr_status(ENC_PCNT, UINT32_MAX);
    ll_enc_setup(ENC_PCNT, DETENT_COUNTS, filter_ticks());

    /* Shared, as ESP-IDF's driver asks for: a line of its own is one fewer for the radio. */
    if (ll_intr_alloc(soc_pcnt_signals[ENC_GROUP].irq_id, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_SHARED,
                      enc_isr, enc, &enc->intr) != ESP_OK)
        goto fail_clk;

    lines_connect(enc->pin_a, enc->pin_b, true);
    s_enc = enc;
    count_start(enc);
    return enc;

fail_clk:
    LL_PERIPH_ATOMIC() {
        pcnt_ll_enable_bus_clock(ENC_GROUP, false);
    }
    ll_clk_src_disable(PCNT_CLK_SRC_DEFAULT);
fail_mem:
    free(enc);
    errno = EIO;
    return NULL;
}

void duneos_hal_encoder_close(duneos_hal_encoder_t *enc)
{
    if (!enc) return;
    if (enc->parked) {
        hal_gpio_wakeup_disable(enc->pin_a);
        hal_gpio_wakeup_disable(enc->pin_b);
    }
    count_stop();
    (void)ll_intr_free(enc->intr);
    lines_connect(enc->pin_a, enc->pin_b, false);
    LL_PERIPH_ATOMIC() {
        pcnt_ll_enable_bus_clock(ENC_GROUP, false);
    }
    ll_clk_src_disable(PCNT_CLK_SRC_DEFAULT);
    s_enc = NULL;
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

/* The counter is clock-gated in light sleep, so a parked encoder is a stopped one. No interrupt is
 * armed on A/B: the wake source is the level alone and the sleep-ready tick reads it back. */
int duneos_hal_encoder_park(duneos_hal_encoder_t *enc)
{
    if (!enc) return -EINVAL;
    if (enc->parked) return 0;

    count_stop();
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
    count_start(enc);
    enc->parked = false;
}

bool duneos_hal_encoder_wake_active(const duneos_hal_encoder_t *enc)
{
    return enc && enc->parked && read_levels(enc) != enc->parked_ab;
}

#ifdef CONFIG_DUNEOS_ENCODER_TRACE
/* Task context only. The pull-up state is reported because the pads keep the pulls they had,
 * while the GPIO fallback sets pull-ups (spec candidate 2). */
int enc_trace_read(enc_trace_t *out)
{
    duneos_hal_encoder_t *enc = s_enc;
    if (!enc) return -ENODEV;

    osal_critical_enter(&s_lock);
    int32_t count = ll_enc_position(ENC_PCNT, &enc->count);
    osal_critical_exit(&s_lock);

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
