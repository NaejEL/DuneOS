/*
 * Comparison probe of the encoder HAL (chosen at configure time, see arch.cmake): never in a shipped
 * image. It opens the encoder before the input driver does, feeds the counter's inputs from the GPIO
 * matrix's two constants, so no pad is driven and no knob is turned, and counts the callbacks. The
 * same file measures hal_encoder.c and hal_encoder_idf.c. It needs no encoder on the board.
 */
#include "board_config.h"
#include "sdkconfig.h"

#include "duneos/driver_init.h"
#include "duneos/hal_encoder.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"

#include "hal/pcnt_ll.h"
#include "hal/pcnt_periph.h"

#include <stdint.h>

#ifndef CONFIG_DUNEOS_DRV_INPUT_ENCODER    /* the kernel lists them with the encoder */
#include "input/enc_decode.c"
#include "input/enc_reconcile.c"
#endif

static const char *TAG = "duneos/enc_probe";

extern const char duneos_hal_periph_idf_marker __attribute__((weak));

#ifdef DUNEOS_ENCODER_COUNTS_PER_DETENT
#define PROBE_DETENT DUNEOS_ENCODER_COUNTS_PER_DETENT
#else
static const int s_default_detent = 4;     /* as hal_encoder.c */
#define PROBE_DETENT s_default_detent
#endif

/* Without an encoder any input pad does: the probe takes the counter off it before it counts. */
#ifdef DUNEOS_ENCODER_A_PIN
#define PROBE_PIN_A DUNEOS_ENCODER_A_PIN
#define PROBE_PIN_B DUNEOS_ENCODER_B_PIN
#else
#define PROBE_PIN_A 0
#define PROBE_PIN_B 0
#endif

#define PROBE_UNITS         2       /* every unit either backend uses */
#define PROBE_DETENTS       200
#define PROBE_HELD_DETENTS  50
#define PROBE_SETTLE_US     200u
#define PROBE_HELD_EDGE_US  20u     /* above the T-Embed's 5 us filter */

static volatile int32_t s_events;
static unsigned         s_gray;     /* index in the clockwise cycle 00, 10, 11, 01 */
static osal_spinlock_t  s_mux = OSAL_SPINLOCK_INIT;

static void on_detent(int delta, void *ctx)
{
    (void)ctx;
    s_events += delta;
}

static void feed(void)
{
    static const uint8_t a_level[] = { 0, 1, 1, 0 };
    static const uint8_t b_level[] = { 0, 0, 1, 1 };
    int a = a_level[s_gray] ? GPIO_MATRIX_CONST_ONE_INPUT : GPIO_MATRIX_CONST_ZERO_INPUT;
    int b = b_level[s_gray] ? GPIO_MATRIX_CONST_ONE_INPUT : GPIO_MATRIX_CONST_ZERO_INPUT;
    /* One line changes at a time: its level input first, the edge input last. A knob moves both units
     * at once; here the one that interrupts comes last, or the handler would run between the two. */
    for (int u = PROBE_UNITS - 1; u >= 0; u--) {
        ll_pad_matrix_in(b, (uint32_t)soc_pcnt_signals[0].units[u].channels[0].ctl_sig_id_matrix);
        ll_pad_matrix_in(a, (uint32_t)soc_pcnt_signals[0].units[u].channels[1].ctl_sig_id_matrix);
        ll_pad_matrix_in(a, (uint32_t)soc_pcnt_signals[0].units[u].channels[0].pulse_sig_id_matrix);
        ll_pad_matrix_in(b, (uint32_t)soc_pcnt_signals[0].units[u].channels[1].pulse_sig_id_matrix);
    }
}

static void turn(int counts, uint32_t edge_us)
{
    int step = counts < 0 ? 3 : 1;
    for (int n = counts < 0 ? -counts : counts; n > 0; n--) {
        s_gray = (s_gray + (unsigned)step) & 3u;
        feed();
        duneos_hal_delay_us(edge_us);
    }
}

static int32_t events_of(int counts, uint32_t edge_us)
{
    int32_t before = s_events;
    turn(counts, edge_us);
    duneos_hal_delay_us(PROBE_SETTLE_US);
    return s_events - before;
}

static void enc_probe_run(void)
{
    const duneos_hal_encoder_config_t cfg = { .pin_a = PROBE_PIN_A, .pin_b = PROBE_PIN_B, .cb = on_detent };
    duneos_hal_encoder_t *enc = duneos_hal_encoder_open(&cfg);
    klog_i(TAG, "backend=%s, esp-idf 6.1.1, %d counts a detent", &duneos_hal_periph_idf_marker ? "idf" : "ll",
           PROBE_DETENT);
    if (!enc) {
        klog_e(TAG, "open failed");
        return;
    }
#ifdef HAL_PROBE_ALONE
    pcnt_dev_t *hw = PCNT_LL_GET_HW(0);
    klog_i(TAG, "unit 0: conf0=0x%08x conf1=0x%08x conf2=0x%08x", (unsigned)hw->conf_unit[0].conf0.val,
           (unsigned)hw->conf_unit[0].conf1.val, (unsigned)hw->conf_unit[0].conf2.val);
#endif

    /* The lines leave the pads here, which may be an edge or two: the counter starts again after. */
    s_gray = 0;
    feed();
    duneos_hal_delay_us(PROBE_SETTLE_US);
    (void)duneos_hal_encoder_park(enc);
    duneos_hal_encoder_resume(enc);
    s_events = 0;

    static const uint32_t edges_us[] = { 500, 100, 20 };
    int32_t cw[3], ccw[3];
    bool all = true;
    for (unsigned i = 0; i < 3; i++) {
        cw[i] = events_of(PROBE_DETENTS * PROBE_DETENT, edges_us[i]);
        ccw[i] = events_of(-PROBE_DETENTS * PROBE_DETENT, edges_us[i]);
        all = all && cw[i] == PROBE_DETENTS && ccw[i] == -PROBE_DETENTS;
    }
    klog_i(TAG, "turn, 500, 100 and 20 us an edge: %d/%d %d/%d %d/%d want +-%d %s", (int)cw[0], (int)ccw[0],
           (int)cw[1], (int)ccw[1], (int)cw[2], (int)ccw[2], PROBE_DETENTS, all ? "ok" : "FAIL");

    int32_t before = s_events;
    for (int i = 0; i < PROBE_DETENTS; i++) {
        turn(PROBE_DETENT - 1, PROBE_HELD_EDGE_US);
        turn(1 - PROBE_DETENT, PROBE_HELD_EDGE_US);
    }
    duneos_hal_delay_us(PROBE_SETTLE_US);
    klog_i(TAG, "bounce inside a detent: %d want 0 %s", (int)(s_events - before),
           s_events == before ? "ok" : "FAIL");

    /* What a flash write does to a handler in flash: it cannot run while the knob turns. */
    before = s_events;
    osal_critical_enter(&s_mux);
    turn(PROBE_HELD_DETENTS * PROBE_DETENT, PROBE_HELD_EDGE_US);
    osal_critical_exit(&s_mux);
    duneos_hal_delay_us(PROBE_SETTLE_US);
    int32_t held = s_events - before;
    klog_i(TAG, "handler held off for %d detents: %d reported %s", PROBE_HELD_DETENTS, (int)held,
           held == PROBE_HELD_DETENTS ? "ok" : "LOST");
    duneos_hal_encoder_close(enc);
}

/* Before the input driver opens the encoder. */
DUNEOS_DRIVER_REGISTER(1, enc_probe_run);
