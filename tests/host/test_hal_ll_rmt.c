/*
 * The shipped infrared and strip HALs over the shipped RMT layer (hal_ir.c, hal_ledstrip.c, ll_rmt.c,
 * ll_rmt_xfer.h), staged so that ll_idf.h is the stand-in, against a model of the RMT: transmitters
 * that read their memory in a ring, receivers that listen to a transmitter's pad, one interrupt.
 * Time passes only in the waits. Two chip shapes: FAKE_ESP32, or the ESP32-S3.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "hal_ir.c"
#include "hal_ledstrip.c"
#include "ll_rmt.c"

#include "duneos/lirc_ioctl.h"

#define SRC_HZ      80000000u
#define WORDS       SOC_RMT_MEM_WORDS_PER_CHANNEL
#define LOG_MAX     60000

rmt_dev_t RMT;
rmt_ram_t RMTMEM;
const fake_rmt_signals_t soc_rmt_signals[1] = { { .irq = 7, .channels = {
    {10, 30}, {11, 31}, {12, 32}, {13, 33}, {14, 34}, {15, 35}, {16, 36}, {17, 37} } } };

typedef struct { uint8_t level; uint32_t ticks; } run_t;

static run_t    g_wire[LOG_MAX];             /* what the watched transmitter put out */
static size_t   g_wire_n;
static uint64_t g_now_ns, g_next_ns[8];
static int      g_lock, g_clk, g_intrs, g_sems, g_route[49], g_rx_from[8];
static void   (*g_isr)(void *);
static uint32_t g_isr_late_ns;               /* the interrupt runs this long after its cause */
static uint64_t g_isr_at;
static bool     g_stall;                     /* the transmitters' clock has stopped */
static bool     g_alloc_fails;

static bool fake_sem[16];

/* ---- the SDK's stand-ins ---- */
bool     ll_clk_src_enable(int src) { (void)src; g_clk++; return true; }
void     ll_clk_src_disable(int src) { (void)src; g_clk--; }
uint32_t ll_clk_src_hz(int src, bool exact) { (void)src; (void)exact; return SRC_HZ; }
esp_err_t ll_intr_alloc(int s, int f, void (*h)(void *), void *a, intr_handle_t *o)
{
    (void)a; CHECK_INT(s, 7); CHECK(f & ESP_INTR_FLAG_SHARED); CHECK_INT(g_lock, 0);
    if (g_alloc_fails) return ESP_ERR_NO_MEM;
    g_isr = h; g_intrs++; *o = &g_isr; return ESP_OK;
}
esp_err_t ll_intr_free(intr_handle_t h) { CHECK(h == &g_isr); g_isr = NULL; g_intrs--; return ESP_OK; }
void ll_gpio_route_out(int gpio, uint32_t sig) { g_route[gpio] = (int)sig; }
void ll_gpio_release(int gpio) { g_route[gpio] = 0; }
void gpio_ll_output_disable(gpio_dev_t *g, uint32_t p) { (void)g; (void)p; }
void ll_pad_func_sel(gpio_dev_t *g, uint8_t gpio, uint32_t f) { (void)g; (void)gpio; (void)f; }
void ll_pad_matrix_in(int gpio, uint32_t sig) { g_rx_from[sig - 30] = gpio == GPIO_MATRIX_CONST_ZERO_INPUT ? -1 : gpio; }

void osal_critical_enter(osal_spinlock_t *l) { (void)l; CHECK_INT(g_lock, 0); g_lock++; }
void osal_critical_exit(osal_spinlock_t *l) { (void)l; g_lock--; }
void osal_critical_enter_isr(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_isr(osal_spinlock_t *l) { osal_critical_exit(l); }
void osal_yield_from_isr(bool w) { (void)w; }
osal_sem_t osal_sem_create_binary(void)
{ g_sems++; for (int i = 0; i < 16; i++) if (!fake_sem[i]) { static bool store[16]; fake_sem[i] = true; store[i] = false; return (osal_sem_t)&store[i]; } return NULL; }
void osal_sem_destroy(osal_sem_t s) { (void)s; g_sems--; memset(fake_sem, 0, sizeof fake_sem); }
int  osal_sem_give_from_isr(osal_sem_t s, bool *w) { *(bool *)s = true; *w = true; return 0; }

/* ---- the block ---- */
static void rx_feed(int pad, uint8_t level, uint32_t ticks_us, bool idle);

static void tx_step(int c)
{
    fake_chan_t *t = &RMT.tx[c];
    uint32_t w = RMTMEM.block[c].word[t->rd];
    uint32_t len = 0;
    int pad = -1;
    for (int p = 0; p < 49; p++) if (g_route[p] == 10 + c) pad = p;
    for (int half = 0; half < 2; half++) {
        uint32_t run = (w >> (16 * half)) & 0xFFFFu, d = run & 0x7FFFu;
        if (d == 0 && len) {                    /* the end marker comes after the first run */
            RMTMEM.block[c].word[t->rd] = 0;
            g_next_ns[c] += (uint64_t)len * t->div * 1000000000ull / SRC_HZ;
            t->sent++;
            return;
        }
        if (d == 0) {
            t->running = false;
            RMT.int_raw |= RMT_LL_EVENT_TX_DONE(c);
            rx_feed(pad, 0, 1000000, true);
            break;
        }
        if (g_wire_n < LOG_MAX) g_wire[g_wire_n++] = (run_t){ (uint8_t)(run >> 15), d };
        rx_feed(pad, (uint8_t)(run >> 15), d, false);
        len += d;
    }
    t->rd = (t->rd + 1) % (t->blocks * WORDS);
    if (++t->sent % t->limit == 0) RMT.int_raw |= RMT_LL_EVENT_TX_THRES(c);
    g_next_ns[c] += (uint64_t)len * t->div * 1000000000ull / SRC_HZ;
}

#ifndef FAKE_ESP32
static run_t    g_rx_run[4];
static uint32_t g_rx_sym[4];
static bool     g_rx_odd[4];

static void rx_put(int c, run_t r)
{
    fake_chan_t *x = &RMT.rx[c];
    uint32_t v = ((uint32_t)r.level << 15) | r.ticks;
    if (!g_rx_odd[c]) { g_rx_sym[c] = v; g_rx_odd[c] = true; if (r.ticks) return; }
    else g_rx_sym[c] |= v << 16;
    g_rx_odd[c] = false;
    if (x->owner != RMT_LL_MEM_OWNER_HW) fake_viol(&RMT, "the receiver wrote while software owned the memory");
    RMTMEM.block[c + 4].word[x->wr] = g_rx_sym[c];
    x->wr = (x->wr + 1) % WORDS;
    if (++x->in_half == x->limit) { x->in_half = 0; RMT.int_raw |= RMT_LL_EVENT_RX_THRES(c); }
}

static void rx_feed(int pad, uint8_t level, uint32_t ticks, bool idle)
{
    for (int c = 0; c < 4; c++) {
        fake_chan_t *x = &RMT.rx[c];
        if (pad < 0 || g_rx_from[c + 4] != pad || !x->running) continue;
        if (g_rx_run[c].ticks && g_rx_run[c].level != level) { rx_put(c, g_rx_run[c]); g_rx_run[c].ticks = 0; }
        if (idle || ticks > x->idle) {
            if (g_rx_run[c].ticks == 0 && x->wr == 0 && !g_rx_odd[c] && x->in_half == 0) continue;
            rx_put(c, (run_t){ level, 0 });
            g_rx_run[c].ticks = 0;
            RMT.int_raw |= RMT_LL_EVENT_RX_DONE(c);
            x->running = false;
        } else {
            g_rx_run[c] = (run_t){ level, g_rx_run[c].ticks + ticks };
        }
    }
}
#else
static void rx_feed(int pad, uint8_t level, uint32_t ticks, bool idle) { (void)pad; (void)level; (void)ticks; (void)idle; }
#endif

static void isr_if_due(void)
{
    if (!(RMT.int_raw & RMT.int_ena) || !g_isr) { g_isr_at = 0; return; }
    if (!g_isr_at) g_isr_at = g_now_ns + g_isr_late_ns;
    if (g_now_ns < g_isr_at) return;
    g_isr_at = 0;
    g_isr(NULL);
}

static void run_until(uint64_t end)
{
    for (;;) {
        isr_if_due();
        int next = -1;
        for (int c = 0; c < 8; c++) {
            if (!RMT.tx[c].running || g_stall) { g_next_ns[c] = g_now_ns; continue; }
            if (RMT.tx[c].sent == 0) g_next_ns[c] = g_now_ns;       /* just started */
            if (next < 0 || g_next_ns[c] < g_next_ns[next]) next = c;
        }
        uint64_t t = next >= 0 ? g_next_ns[next] : UINT64_MAX;
        if (g_isr_at && g_isr_at < t) { g_now_ns = g_isr_at; continue; }
        if (t > end) { if (g_now_ns < end) g_now_ns = end; return; }
        if (t > g_now_ns) g_now_ns = t;
        tx_step(next);
    }
}

int osal_sem_take(osal_sem_t s, uint32_t ms)
{
    CHECK_INT(g_lock, 0);
    uint64_t end = g_now_ns + (uint64_t)ms * 1000000ull;
    while (ms && !*(bool *)s && g_now_ns < end)
        run_until(g_now_ns + 1000 < end ? g_now_ns + 1000 : end);
    if (!*(bool *)s) return -ETIMEDOUT;
    *(bool *)s = false;
    return 0;
}
void     osal_delay_ms(uint32_t ms) { run_until(g_now_ns + (uint64_t)ms * 1000000ull); }
void     duneos_hal_delay_us(uint32_t us) { run_until(g_now_ns + (uint64_t)us * 1000ull); }
uint64_t duneos_hal_monotonic_us(void) { return g_now_ns / 1000u; }
uint32_t rmt_ll_tx_get_interrupt_status_raw(rmt_dev_t *d, uint32_t c)
{ return d->int_raw & (RMT_LL_EVENT_TX_MASK(c)); }

static void clean(void)
{
    if (RMT.viol) fprintf(stderr, "  a rule of the hardware was broken: %s\n", RMT.why);
    CHECK_INT(RMT.viol, 0);
    CHECK_INT(g_clk, 0);
    CHECK_INT(g_intrs, 0);
    CHECK_INT(g_sems, 0);
    CHECK_INT(s_used, 0);
    CHECK(!RMT.bus);
    CHECK(s_links == NULL);
}

static void wire_clear(void) { g_wire_n = 0; }

/* Runs of one level are one run on the wire. */
static size_t wire_merge(void)
{
    size_t n = 0;
    for (size_t i = 0; i < g_wire_n; i++) {
        if (n && g_wire[n - 1].level == g_wire[i].level) g_wire[n - 1].ticks += g_wire[i].ticks;
        else g_wire[n++] = g_wire[i];
    }
    return n;
}

/* ---- infrared transmit ---- */

static uint32_t g_words[3000];

static uint32_t want_us(size_t i) { return 40u + (uint32_t)(i * 37u % 900u); }

static void test_a_frame_of_any_length_leaves_whole(void)
{
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    CHECK_INT(duneos_hal_ir_tx_claim(5), -EBUSY);
    CHECK_INT(RMT.tx[0].div, 80);
    CHECK(RMT.tx[0].wrap && !RMT.tx[0].loop);
    CHECK_INT(RMT.tx[0].blocks * WORDS >= 64, 1);
    for (size_t n = 1; n < 2600; n += n < 420 ? 1 : 211) {
        for (size_t i = 0; i < n; i++)
            g_words[i] = (i & 1u ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | want_us(i);
        wire_clear();
        int rc = duneos_hal_ir_tx_send(0, 50, g_words, n, NULL);
        size_t got = wire_merge(), bad = 0;
        for (size_t i = 0; i < got && i < n; i++)
            bad += g_wire[i].level != ((i & 1u) ^ 1u) || g_wire[i].ticks != want_us(i);
        if (rc != 0 || got != n || bad) {
            CHECK_INT(rc, 0); CHECK_INT(got, n); CHECK_INT(bad, 0);
            fprintf(stderr, "  frame of %zu runs\n", n);
            break;
        }
        CHECK(!RMT.tx[0].running);
        CHECK_INT(RMT.int_ena, 0);
    }
    /* A run longer than the 15-bit field is split, never cut short. */
    g_words[0] = LIRC_MODE2_PULSE | 100000u; g_words[1] = LIRC_MODE2_SPACE | 70000u; g_words[2] = LIRC_MODE2_PULSE | 5u;
    wire_clear();
    CHECK_INT(duneos_hal_ir_tx_send(0, 50, g_words, 3, NULL), 0);
    CHECK_INT(wire_merge(), 3);
    CHECK_INT(g_wire[0].ticks, 100000); CHECK_INT(g_wire[1].ticks, 70000); CHECK_INT(g_wire[2].ticks, 5);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    clean();
}

/* The interrupt may come late by less than half the ring. */
static void test_a_late_interrupt_leaves_no_hole(void)
{
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    g_isr_late_ns = 1500000;                 /* 1.5 ms against 32 symbols of 2 x 50 us at least */
    for (size_t i = 0; i < 1000; i++)
        g_words[i] = (i & 1u ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | 50u;
    wire_clear();
    CHECK_INT(duneos_hal_ir_tx_send(0, 50, g_words, 1000, NULL), 0);
    CHECK_INT(wire_merge(), 1000);
    g_isr_late_ns = 0;
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    clean();
}

static void test_the_carrier_is_the_one_asked_for(void)
{
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    g_words[0] = LIRC_MODE2_PULSE | 560;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_words, 1, NULL), 0);
    CHECK(RMT.tx[0].carrier);
    CHECK_INT(RMT.tx[0].high + RMT.tx[0].low, SRC_HZ / 38000);
    CHECK_INT(RMT.tx[0].high, SRC_HZ / 38000 * 33 / 100);
    CHECK_INT(duneos_hal_ir_tx_send(0, 33, g_words, 1, NULL), 0);
    CHECK(!RMT.tx[0].carrier);
    CHECK_INT(duneos_hal_ir_tx_send(38000, 0, g_words, 1, NULL), -EINVAL);
    CHECK_INT(duneos_hal_ir_tx_send(38000, 100, g_words, 1, NULL), -EINVAL);
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_words, 0, NULL), -EINVAL);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, g_words, 1, NULL), -EINVAL);
    clean();
}

static unsigned g_go_on, g_cancel_at;
static bool go_on(void *ctx) { (void)ctx; g_go_on++; return !(g_cancel_at && g_go_on >= g_cancel_at); }
static const duneos_hal_tx_wait_t s_slices = { 100, go_on, NULL };

static void test_a_cancelled_or_stalled_frame_is_stopped_and_the_next_goes_out(void)
{
    static uint32_t frame[] = { LIRC_MODE2_PULSE | 9000, LIRC_MODE2_SPACE | 4500000, LIRC_MODE2_PULSE | 560,
                                LIRC_MODE2_SPACE | 5000000 };
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    g_go_on = 0; g_cancel_at = 3;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, frame, 4, &s_slices), -EINTR);
    CHECK_INT(g_go_on, 3);
    CHECK(!RMT.tx[0].running);
    CHECK_INT(RMT.int_ena, 0);
    g_cancel_at = 0; g_go_on = 0;
    wire_clear();
    uint64_t t0 = g_now_ns;
    CHECK_INT(duneos_hal_ir_tx_send(38000, 33, frame, 4, &s_slices), 0);
    CHECK_INT((g_now_ns - t0) / 1000000, 9509);
    CHECK_INT(g_go_on, 95);                 /* a slice is never longer than asked */
    CHECK_INT(wire_merge(), 4);
#ifndef FAKE_ESP32
    g_stall = true;
    CHECK_INT(duneos_hal_ir_tx_send(0, 33, frame, 1, &s_slices), -ETIMEDOUT);
    g_stall = false;
#endif
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    clean();
}

/* ---- the strip ---- */

static uint32_t strip_bits(uint8_t *out, size_t max)
{
    uint32_t bits = 0;
    memset(out, 0, max);
    for (size_t i = 0; i + 1 < g_wire_n && bits / 8 < max; i += 2) {
        if (!g_wire[i].level) break;
        if (g_wire[i].ticks > g_wire[i + 1].ticks) out[bits / 8] |= (uint8_t)(0x80u >> (bits % 8));
        bits++;
    }
    return bits;
}

static void test_the_strip_gets_its_bytes_and_its_latch(void)
{
    uint8_t wire[60], back[61];
    for (size_t i = 0; i < sizeof wire; i++) wire[i] = (uint8_t)(i * 29 + 3);
    CHECK_INT(duneos_hal_ledstrip_claim(0, 15, LEDSTRIP_CHIP_WS2812), 0);
    CHECK_INT(duneos_hal_ledstrip_claim(0, 15, LEDSTRIP_CHIP_WS2812), -EBUSY);
    CHECK_INT(RMT.tx[0].div, 4);
    CHECK_INT(RMT.tx[0].blocks, 1);
    g_isr_late_ns = 10000;                   /* a third of the 24 symbols of 1.25 us left */
    for (size_t len = 1; len <= sizeof wire; len++) {
        wire_clear();
        CHECK_INT(duneos_hal_ledstrip_send(0, wire, len, 100, NULL), 0);
        CHECK_INT(strip_bits(back, sizeof back), len * 8);
        CHECK(memcmp(wire, back, len) == 0);
        run_t last = g_wire[g_wire_n - 1];
        CHECK_INT(last.level, 0);
        CHECK(last.ticks / 20u >= ledstrip_latch_us(LEDSTRIP_CHIP_WS2812));
    }
    g_isr_late_ns = 0;
    CHECK_INT(duneos_hal_ledstrip_send(0, wire, sizeof wire, 0, NULL), -ETIMEDOUT);
    CHECK(!RMT.tx[0].running);
    wire_clear();
    CHECK_INT(duneos_hal_ledstrip_send(0, wire, sizeof wire, 100, NULL), 0);
    CHECK_INT(strip_bits(back, sizeof back), sizeof wire * 8);
    CHECK_INT(duneos_hal_ledstrip_release(0), 0);
    CHECK_INT(duneos_hal_ledstrip_release(0), 0);
    CHECK_INT(duneos_hal_ledstrip_send(0, wire, 1, 100, NULL), -EINVAL);
    clean();
}

static void test_channels_run_out_with_ebusy_and_come_back(void)
{
    int taken = 0;
    for (unsigned id = 0; id < DUNEOS_HAL_LEDSTRIP_MAX; id++)
        taken += duneos_hal_ledstrip_claim(id, 10 + (int)id, LEDSTRIP_CHIP_WS2812) == 0;
    CHECK_INT(taken, DUNEOS_HAL_LEDSTRIP_MAX);
#ifndef FAKE_ESP32
    CHECK_INT(duneos_hal_ir_tx_claim(5), -EBUSY);
    CHECK_INT(duneos_hal_ledstrip_release(1), 0);
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);             /* one block where it asks for two */
    CHECK_INT(RMT.tx[1].blocks, 1);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
#endif
    for (unsigned id = 0; id < DUNEOS_HAL_LEDSTRIP_MAX; id++)
        CHECK_INT(duneos_hal_ledstrip_release(id), 0);
    clean();
}

static void test_an_open_that_fails_gives_everything_back(void)
{
    g_alloc_fails = true;
    CHECK_INT(duneos_hal_ir_tx_claim(5), -ENOMEM);
    CHECK_INT(duneos_hal_ledstrip_claim(0, 15, LEDSTRIP_CHIP_WS2812), -ENOMEM);
    g_alloc_fails = false;
    CHECK_INT(duneos_hal_ir_tx_claim(-1), -EINVAL);
    clean();
}

/* ---- receive ---- */
#ifndef FAKE_ESP32

static run_t  g_heard[4000];
static size_t g_heard_n;
static int    g_frames, g_chunks;

static void heard_run(void *ctx, int level, uint32_t us)
{ (void)ctx; if (us && g_heard_n < 4000) g_heard[g_heard_n++] = (run_t){ (uint8_t)level, us }; }
static bool heard_end(void *ctx) { (void)ctx; g_frames++; return true; }
static bool heard_chunk(void *ctx) { (void)ctx; g_chunks++; return false; }
static const duneos_hal_ir_rx_ops_t s_heard = { heard_run, heard_end, heard_chunk };

static void test_a_receiver_hears_every_frame_length(void)
{
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    CHECK_INT(duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_REMOTE, 5, 20000, &s_heard, NULL), 0);
    CHECK_INT(duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_REMOTE, 5, 20000, &s_heard, NULL), -EBUSY);
    CHECK_INT(duneos_hal_ir_rx_start(DUNEOS_HAL_IR_RX_SUBGHZ, 5, 10000, &s_heard, NULL), 0);
    CHECK_INT(RMT.rx[0].filter, 240);
    CHECK_INT(RMT.rx[0].idle, 20000);
    CHECK_INT(RMT.rx[1].idle, 10000);
    CHECK_INT(duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_SUBGHZ), 0);
    for (int late = 0; late <= 1; late++) {
        g_isr_late_ns = late ? 800000 : 0;       /* 0.8 ms against 24 symbols of 80 us at least */
        for (size_t n = 1; n < 700; n += 2) {
            for (size_t i = 0; i < n; i++)
                g_words[i] = (i & 1u ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | want_us(i);
            g_heard_n = 0; g_frames = 0;
            CHECK_INT(duneos_hal_ir_tx_send(0, 50, g_words, n, NULL), 0);
            osal_delay_ms(5);
            size_t bad = 0;
            for (size_t i = 0; i < g_heard_n; i++)
                bad += g_heard[i].level != ((i & 1u) ^ 1u) || g_heard[i].ticks != want_us(i);
            if (g_heard_n != n || bad || g_frames != 1) {
                CHECK_INT(g_heard_n, n); CHECK_INT(bad, 0); CHECK_INT(g_frames, 1);
                fprintf(stderr, "  frame of %zu runs, late %d\n", n, late);
                break;
            }
        }
    }
    g_isr_late_ns = 0;
    CHECK(g_chunks > 100);
    CHECK_INT(duneos_hal_ir_rx_set_timeout(DUNEOS_HAL_IR_RX_REMOTE, 32768), -EINVAL);
    CHECK_INT(duneos_hal_ir_rx_set_timeout(DUNEOS_HAL_IR_RX_REMOTE, 5000), 0);
    CHECK_INT(RMT.rx[0].idle, 20000);            /* from the next frame on */
    CHECK_INT(duneos_hal_ir_tx_send(0, 50, g_words, 1, NULL), 0);
    osal_delay_ms(5);
    CHECK_INT(RMT.rx[0].idle, 5000);

    g_heard_n = 0;
    CHECK_INT(duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE), 0);
    CHECK_INT(duneos_hal_ir_rx_stop(DUNEOS_HAL_IR_RX_REMOTE), 0);
    CHECK_INT(duneos_hal_ir_tx_send(0, 50, g_words, 1, NULL), 0);
    CHECK_INT(g_heard_n, 0);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    clean();
}

static void test_the_sub_ghz_transmitter_and_the_remote_go_together(void)
{
    CHECK_INT(duneos_hal_ir_tx_claim(5), 0);
    CHECK_INT(duneos_hal_rf_tx_claim(6), 0);
    CHECK_INT(RMT.tx[2].blocks, 2);
    g_words[0] = LIRC_MODE2_PULSE | 300; g_words[1] = LIRC_MODE2_SPACE | 300;
    wire_clear();
    CHECK_INT(duneos_hal_rf_tx_send(g_words, 2, NULL), 0);
    CHECK_INT(wire_merge(), 2);
    CHECK_INT(duneos_hal_rf_tx_release(), 0);
    CHECK_INT(duneos_hal_ir_tx_release(), 0);
    clean();
}
#endif

int main(void)
{
    test_a_frame_of_any_length_leaves_whole();
    test_a_late_interrupt_leaves_no_hole();
    test_the_carrier_is_the_one_asked_for();
    test_a_cancelled_or_stalled_frame_is_stopped_and_the_next_goes_out();
    test_the_strip_gets_its_bytes_and_its_latch();
    test_channels_run_out_with_ebusy_and_come_back();
    test_an_open_that_fails_gives_everything_back();
#ifndef FAKE_ESP32
    test_a_receiver_hears_every_frame_length();
    test_the_sub_ghz_transmitter_and_the_remote_go_together();
    return t_report("test_hal_ll_rmt_s3");
#else
    return t_report("test_hal_ll_rmt_esp32");
#endif
}
