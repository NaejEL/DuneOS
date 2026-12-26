/*
 * Comparison probe of the infrared and strip HALs (chosen at configure time, see arch.cmake): never
 * in a shipped image. It claims the board's channels, reads the RMT registers back, sends black frames
 * to the strip, and on the ESP32-S3 sends long infrared frames while a receiver listens to the same
 * pad, so every symbol is checked with no optics and no hand. The same file measures the shipped
 * backends and hal_ir_idf.c, hal_ledstrip_idf.c. The sub-GHz transmitter is claimed on the infrared pad:
 * its registers are read, the radio's pad is never driven.
 */
#include "board_config.h"
#include "sdkconfig.h"

#include "duneos/driver_init.h"
#include "duneos/hal_ir.h"
#include "duneos/hal_ledstrip.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/ledstrip_core.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/osal.h"

#include "soc/rmt_struct.h"
#include "soc/soc_caps.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static const char *TAG = "duneos/rmt_probe";

extern const char duneos_hal_periph_idf_marker __attribute__((weak));

/* The registers are for the comparison of the backends, which has the log to itself (arch.cmake). */
static void registers(const char *step)
{
#ifndef HAL_PROBE_ALONE
    (void)step;
#elif CONFIG_IDF_TARGET_ESP32
    klog_i(TAG, "%s: ch0 conf0=0x%08x conf1=0x%08x lim=%u wrap=%u duty=0x%08x", step,
           (unsigned)RMT.conf_ch[0].conf0.val, (unsigned)RMT.conf_ch[0].conf1.val,
           (unsigned)RMT.tx_lim_ch[0].limit, (unsigned)RMT.apb_conf.mem_tx_wrap_en,
           (unsigned)RMT.carrier_duty_ch[0].val);
#else
    klog_i(TAG, "%s: sys=0x%08x tx0 conf0=0x%08x lim=0x%08x duty=0x%08x tx2 conf0=0x%08x lim=0x%08x", step,
           (unsigned)RMT.sys_conf.val, (unsigned)RMT.chnconf0[0].val, (unsigned)RMT.chn_tx_lim[0].val,
           (unsigned)RMT.chncarrier_duty[0].val, (unsigned)RMT.chnconf0[2].val, (unsigned)RMT.chn_tx_lim[2].val);
    if (!RMT.chmconf[0].conf1.rx_en_chm)
        return;
    klog_i(TAG, "%s: rx0 conf0=0x%08x conf1=0x%08x lim=0x%08x", step, (unsigned)RMT.chmconf[0].conf0.val,
           (unsigned)RMT.chmconf[0].conf1.val, (unsigned)RMT.chm_rx_lim[0].val);
#endif
}

#ifdef DUNEOS_LEDSTRIP0_PIN
#define PROBE_STRIP       (DUNEOS_HAL_LEDSTRIP_MAX - 1)     /* no strip of the board has this number */
#define PROBE_FRAMES      50
#define PROBE_TIMEOUT_MS  100u
#define PROBE_SLACK_US    200u

static void strip_probe(void)
{
    static const uint8_t black[3 * DUNEOS_LEDSTRIP0_SIZE];
    int rc = duneos_hal_ledstrip_claim(PROBE_STRIP, DUNEOS_LEDSTRIP0_PIN, DUNEOS_LEDSTRIP0_CHIP);
    if (rc != 0) {
        klog_e(TAG, "strip claim: %d", rc);
        return;
    }
    registers("strip");
    uint32_t want = ledstrip_frame_us((ledstrip_chip_t)DUNEOS_LEDSTRIP0_CHIP, DUNEOS_LEDSTRIP0_SIZE);
    uint32_t least = UINT32_MAX, most = 0;
    for (int i = 0; i < PROBE_FRAMES && rc == 0; i++) {
        uint64_t t0 = duneos_hal_monotonic_us();
        rc = duneos_hal_ledstrip_send(PROBE_STRIP, black, sizeof(black), PROBE_TIMEOUT_MS, NULL);
        uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0);
        least = us < least ? us : least;
        most = us > most ? us : most;
    }
    klog_i(TAG, "strip: %d black frames rc=%d, %u..%u us, on the wire %u us %s", PROBE_FRAMES, rc,
           (unsigned)least, (unsigned)most, (unsigned)want,
           rc == 0 && least >= want && least <= want + PROBE_SLACK_US ? "ok" : "FAIL");
    int late = duneos_hal_ledstrip_send(PROBE_STRIP, black, sizeof(black), 0, NULL);
    rc = duneos_hal_ledstrip_send(PROBE_STRIP, black, sizeof(black), PROBE_TIMEOUT_MS, NULL);
    klog_i(TAG, "strip: a frame not waited for: %d, the next: %d %s", late, rc,
           late == -ETIMEDOUT && rc == 0 ? "ok" : "FAIL");
    (void)duneos_hal_ledstrip_release(PROBE_STRIP);
}
#endif

#ifdef DUNEOS_IR_TX_PIN
#if !SOC_RMT_SUPPORT_RX_PINGPONG
#error "the probe listens to the transmitter: it needs a receiver"
#endif
#define PROBE_RUNS         900u
#define PROBE_IDLE_US      20000u
#define PROBE_WAIT_MS      200u
#define PROBE_SLICE_MS     10u
#define PROBE_CARRIER      38000u             /* Hz */
#define PROBE_DUTY_PCT     33u
#define PROBE_BURST_US     5000u

static uint16_t      *s_got;            /* bit 15 the level, then the microseconds */
static volatile uint32_t s_n;
static osal_sem_t     s_frame;

static void on_run(void *ctx, int level, uint32_t us)
{
    (void)ctx;
    if (us && s_n < PROBE_RUNS)
        s_got[s_n++] = (uint16_t)((level ? 0x8000u : 0u) | (us & 0x7FFFu));
}

static bool on_end(void *ctx)
{
    (void)ctx;
    bool woken = false;
    osal_sem_give_from_isr(s_frame, &woken);
    return woken;
}

static bool give_up(void *ctx) { (void)ctx; return false; }

static uint32_t run_us(uint32_t i)
{
    static const uint16_t us[] = { 20, 35, 60, 21, 560, 1690, 25, 40, 90, 23, 300 };
    return us[i % (sizeof(us) / sizeof(us[0]))];
}

static int listen(uint32_t *n)
{
    int rc = osal_sem_take(s_frame, PROBE_WAIT_MS);
    *n = s_n;
    return rc;
}

static void loop_probe(uint32_t *words)
{
    uint32_t n = 0, bad = 0, first_bad = 0;
    s_n = 0;
    for (uint32_t i = 0; i < PROBE_RUNS; i++)
        words[i] = (i & 1u ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | run_us(i);
    uint64_t t0 = duneos_hal_monotonic_us();
    int rc = duneos_hal_ir_tx_send(0, PROBE_DUTY_PCT, words, PROBE_RUNS - 1u, NULL);
    uint32_t took = (uint32_t)(duneos_hal_monotonic_us() - t0);
    int heard = listen(&n);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t us = s_got[i] & 0x7FFFu, want = run_us(i);
        if ((s_got[i] >> 15) != ((i & 1u) ^ 1u) || us + 1u < want || us > want + 1u) {
            if (!bad++)
                first_bad = i;
        }
    }
    klog_i(TAG, "loop: sent %u runs rc=%d in %u us, heard rc=%d %u runs, %u wrong (first %u) %s",
           PROBE_RUNS - 1u, rc, (unsigned)took, heard, (unsigned)n, (unsigned)bad, (unsigned)first_bad,
           rc == 0 && heard == 0 && n == PROBE_RUNS - 1u && bad == 0 ? "ok" : "FAIL");

    s_n = 0;
    words[0] = LIRC_MODE2_PULSE | PROBE_BURST_US;
    rc = duneos_hal_ir_tx_send(PROBE_CARRIER, PROBE_DUTY_PCT, words, 1, NULL);
    registers("carrier");
    heard = listen(&n);
    uint32_t high = 0;
    for (uint32_t i = 0; i < n; i++)
        high += s_got[i] >> 15 ? s_got[i] & 0x7FFFu : 0;
    klog_i(TAG, "carrier: rc=%d, a burst of %u us heard as %u cycles (want %u), high %u us", rc, PROBE_BURST_US,
           (unsigned)((n + 1u) / 2u), (unsigned)(PROBE_BURST_US * (PROBE_CARRIER / 1000u) / 1000u),
           (unsigned)high);

    /* Cancelled in the middle, then a whole frame again. */
    const duneos_hal_tx_wait_t cancel = { .slice_ms = PROBE_SLICE_MS, .go_on = give_up };
    for (uint32_t i = 0; i < PROBE_RUNS; i++)
        words[i] = (i & 1u ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | run_us(i);
    int cut = duneos_hal_ir_tx_send(0, PROBE_DUTY_PCT, words, PROBE_RUNS - 1u, &cancel);
    (void)listen(&n);
    s_n = 0;
    rc = duneos_hal_ir_tx_send(0, PROBE_DUTY_PCT, words, PROBE_RUNS - 1u, NULL);
    heard = listen(&n);
    klog_i(TAG, "cancel: %d, the next frame rc=%d %u runs %s", cut, rc, (unsigned)n,
           cut == -EINTR && rc == 0 && heard == 0 && n == PROBE_RUNS - 1u ? "ok" : "FAIL");
}

static void ir_probe(void)
{
    static const duneos_hal_ir_rx_ops_t ops = { .run = on_run, .frame_end = on_end };
    uint32_t *words = malloc(PROBE_RUNS * sizeof(*words));
    s_got = malloc(PROBE_RUNS * sizeof(*s_got));
    s_frame = osal_sem_create_binary();
    int tx = words && s_got && s_frame ? duneos_hal_ir_tx_claim(DUNEOS_IR_TX_PIN) : -ENOMEM;
    int rx = tx == 0 ? duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_REMOTE, DUNEOS_IR_TX_PIN, PROBE_IDLE_US, &ops, NULL) : -ENODEV;
    registers("infrared");
    if (tx == 0 && rx == 0)
        loop_probe(words);
    else
        klog_e(TAG, "claim: transmitter %d, receiver %d", tx, rx);
#ifdef DUNEOS_IR_RX_PIN
    /* The same burst through the air: the emitter faces out of the case, so it is no failure to hear nothing. */
    (void)duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE);
    if (tx == 0 && duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_REMOTE, DUNEOS_IR_RX_PIN, PROBE_IDLE_US, &ops, NULL) == 0) {
        static const uint32_t frame[] = { LIRC_MODE2_PULSE | 9000, LIRC_MODE2_SPACE | 4500, LIRC_MODE2_PULSE | 560,
                                          LIRC_MODE2_SPACE | 1690, LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 560,
                                          LIRC_MODE2_PULSE | 560 };
        uint32_t n;
        (void)osal_sem_take(s_frame, 0);
        s_n = 0;
        (void)duneos_hal_ir_tx_send(PROBE_CARRIER, PROBE_DUTY_PCT, frame, sizeof(frame) / sizeof(frame[0]), NULL);
        (void)listen(&n);
        klog_i(TAG, "through the air: %u runs of %u, first %u us", (unsigned)n,
               (unsigned)(sizeof(frame) / sizeof(frame[0])), n ? s_got[0] & 0x7FFFu : 0u);
    }
#endif
    (void)duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE);
    (void)duneos_hal_ir_tx_release();
#ifdef CONFIG_DUNEOS_DRV_SUBGHZ_RX
    int rf = duneos_hal_rf_tx_claim(DUNEOS_IR_TX_PIN);
    registers("sub-GHz");
    klog_i(TAG, "sub-GHz transmitter: claim %d, nothing sent", rf);
    (void)duneos_hal_rf_tx_release();
#endif
    if (s_frame)
        osal_sem_destroy(s_frame);
    free(s_got);
    free(words);
}
#endif

static void rmt_probe_run(void)
{
    klog_i(TAG, "backend=%s, esp-idf 6.1.1", &duneos_hal_periph_idf_marker ? "idf" : "ll");
#ifdef DUNEOS_LEDSTRIP0_PIN
    strip_probe();
#endif
#ifdef DUNEOS_IR_TX_PIN
    ir_probe();
#endif
}

/* Before the strip and infrared drivers. */
DUNEOS_DRIVER_REGISTER(1, rmt_probe_run);
