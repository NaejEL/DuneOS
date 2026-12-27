/*
 * The shipped hal_i2s.c, with its ring (ll_pcm_ring.h) and its divider (ll_i2s_div.h), staged so that
 * ll_idf.h and ll_gdma.h are the stand-ins, against a model of a DMA that goes round the descriptors at
 * the sample rate and never waits for anybody. Time passes only in the waits.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "hal_i2s.c"

#define SRC_HZ     160000000u
#define SPEAKER    400000
#define PIECES     4                /* the DMA moves a buffer in this many steps */

i2s_dev_t g_i2s;
const fake_i2s_sig_t i2s_periph_signal[1] = { { 1, 2, 3, 4, 5, 6, 7 } };

static int16_t  g_out[SPEAKER];     /* what left the port, both slots */
static size_t   g_out_n;
static int16_t  g_mic;              /* the next sample heard */
static uint64_t g_now_ns, g_next_ns;
static bool     g_dma_on, g_dma_tx, g_masked;
static dma_descriptor_align4_t *g_at, *g_eof;
static int      g_piece, g_lock, g_chans, g_clk, g_intrs, g_sems, g_blocks, g_reserved[64];
static int      g_allocs_left = -1; /* -1: no limit */
static int      g_fail_once;        /* the n-th next one fails, and only that one */
static uint32_t g_intr_on, g_intr_raw;
static void   (*g_isr)(void *);
static size_t   g_free = 100000;

/* ---- the kernel's stand-ins ---- */
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
#define LIVE 64
static void *g_live[LIVE];

void *osal_mem_aligned_alloc(size_t a, size_t n, uint32_t f)
{
    CHECK_INT(f, OSAL_MEM_DMA);
    if (g_allocs_left == 0) return NULL;
    if (g_allocs_left > 0) g_allocs_left--;
    if (g_fail_once && --g_fail_once == 0) return NULL;
    void *p = aligned_alloc(16, (n + a + 15) & ~(size_t)15);
    memset(p, 0x5A, n);
    for (int i = 0; i < LIVE; i++) if (!g_live[i]) { g_live[i] = p; break; }
    g_blocks++;
    return p;
}
void osal_mem_free(void *p)
{
    if (!p) return;
    CHECK(!g_dma_on);               /* never under a running DMA */
    for (int i = 0; i < LIVE; i++) if (g_live[i] == p) g_live[i] = NULL;
    g_blocks--;
    free(p);
}
void osal_mem_info(uint32_t f, osal_mem_info_t *o) { (void)f; *o = (osal_mem_info_t){ .total_free = g_free, .largest_free = g_free }; }
void osal_critical_enter(osal_spinlock_t *l) { (void)l; CHECK_INT(g_lock, 0); g_lock++; }
void osal_critical_exit(osal_spinlock_t *l) { (void)l; g_lock--; }
void osal_critical_enter_isr(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_isr(osal_spinlock_t *l) { osal_critical_exit(l); }
void osal_yield_from_isr(bool w) { (void)w; }
static bool g_sem;
osal_sem_t osal_sem_create_binary(void) { if (g_allocs_left == 0) return NULL; g_sems++; g_sem = false; return (osal_sem_t)&g_sem; }
void osal_sem_destroy(osal_sem_t x) { (void)x; g_sems--; }
int  osal_sem_give_from_isr(osal_sem_t x, bool *w) { (void)x; g_sem = true; *w = true; return 0; }

bool     ll_clk_src_enable(int x) { (void)x; g_clk++; return true; }
void     ll_clk_src_disable(int x) { (void)x; g_clk--; }
uint32_t ll_clk_src_hz(int x, bool e) { (void)x; (void)e; return SRC_HZ; }
esp_err_t ll_intr_alloc(int src, int fl, void (*h)(void *), void *a, intr_handle_t *o)
{ (void)fl; (void)a; if (g_allocs_left == 0) return 1; CHECK(src == 102 || src == 111); g_isr = h; g_intrs++; *o = &g_isr; return ESP_OK; }
esp_err_t ll_intr_free(intr_handle_t h) { (void)h; g_isr = NULL; g_intrs--; return ESP_OK; }
void ll_gpio_route_out(int p, uint32_t sig) { CHECK(sig != 0); g_reserved[p]++; }
void ll_gpio_release(int p) { g_reserved[p]--; }

/* ---- the DMA ---- */
static bool g_no_channel;
int  ll_gdma_take(bool tx) { if (g_no_channel) return -1; g_chans++; return tx ? 2 : 1; }
void ll_gdma_give(bool tx, int ch) { CHECK_INT(ch, tx ? 2 : 1); CHECK(!g_dma_on); g_chans--; }
void ll_gdma_connect(bool tx, int ch, int p) { (void)tx; (void)ch; CHECK_INT(p, SOC_GDMA_TRIG_PERIPH_I2S0); }
void ll_gdma_reset(bool tx, int ch) { (void)tx; (void)ch; CHECK(!g_dma_on); }
static double rate_hz(void)
{
    hal_utils_clk_div_t d = g_i2s.mclk[g_dma_tx];
    return SRC_HZ / (d.integer + (double)d.numerator / (d.denominator ? d.denominator : 1)) / 256.0;
}
static uint64_t piece_ns(void)
{
    uint32_t frame = g_dma_tx && g_i2s.mono ? 2 : 4;
    return (uint64_t)(g_at->dw0.length / PIECES / frame * 1e9 / rate_hz());
}
void ll_gdma_start(bool tx, int ch, uint32_t desc)
{
    (void)ch;
    g_at = NULL;
    for (int i = 0; i < LIVE; i++) if (g_live[i] && (uint32_t)(uintptr_t)g_live[i] == desc) g_at = g_live[i];
    CHECK(g_at != NULL);
    CHECK(g_i2s.bus && g_i2s.core && g_i2s.clock[tx] && g_i2s.std[tx] && !g_i2s.run[tx]);
    g_dma_on = true; g_dma_tx = tx; g_piece = 0;
    g_next_ns = g_now_ns + piece_ns();
}
void ll_gdma_stop(bool tx, int ch) { (void)tx; (void)ch; g_dma_on = false; }
void ll_gdma_intr(bool tx, int ch, uint32_t m, bool on) { (void)tx; (void)ch; g_intr_on = on ? g_intr_on | m : g_intr_on & ~m; }
uint32_t ll_gdma_intr_take(bool tx, int ch) { (void)tx; (void)ch; uint32_t v = g_intr_raw & g_intr_on; g_intr_raw = 0; return v; }
uint32_t ll_gdma_eof_desc(bool tx, int ch) { (void)tx; (void)ch; return (uint32_t)(uintptr_t)g_eof; }

static void dma_piece(void)
{
    size_t len = g_at->dw0.length / PIECES;
    int16_t *p = (int16_t *)((uint8_t *)g_at->buffer + g_piece * len);
    CHECK_INT(g_at->dw0.owner, 1);
    if (g_dma_tx) {
        for (size_t i = 0; i < len / 2 && g_out_n + 1 < SPEAKER; i++) {
            g_out[g_out_n++] = p[i];
            if (g_i2s.mono) g_out[g_out_n++] = p[i];
        }
    } else {
        for (size_t i = 0; i < len / 2; i += 2) { p[i] = g_mic; p[i + 1] = (int16_t)-g_mic; g_mic++; }
    }
    if (++g_piece == PIECES) {
        g_piece = 0;
        CHECK_INT(g_at->dw0.suc_eof, 1);
        g_eof = g_at;
        g_at = g_at->next;
        g_intr_raw |= GDMA_LL_EVENT_TX_EOF;
    }
    g_next_ns += piece_ns();
}

static void pass(uint64_t ns)
{
    uint64_t end = g_now_ns + ns;
    for (;;) {
        if (!g_masked && g_isr && (g_intr_raw & g_intr_on)) g_isr(NULL);
        if (!g_dma_on || g_next_ns > end) break;
        g_now_ns = g_next_ns;
        dma_piece();
    }
    g_now_ns = end;
}

int osal_sem_take(osal_sem_t x, uint32_t ms)
{
    (void)x;
    CHECK_INT(g_lock, 0);
    for (uint32_t i = 0; i < ms * 10u && !g_sem; i++) pass(100000);
    bool had = g_sem;
    g_sem = false;
    return had ? 0 : -ETIMEDOUT;
}

/* ---- the tests ---- */
static const duneos_hal_i2s_config_t s_cfg = { 41, 43, 42, 8000, 1, 4, 240, 6144 };

static void clean(void)
{
    CHECK_INT(duneos_hal_i2s_close(), 0);
    CHECK_INT(g_blocks, 0); CHECK_INT(g_chans, 0); CHECK_INT(g_clk, 0); CHECK_INT(g_intrs, 0); CHECK_INT(g_sems, 0);
    CHECK(!g_i2s.bus && !g_i2s.run[0] && !g_i2s.run[1] && !g_dma_on);
    for (int i = 0; i < 64; i++) CHECK_INT(g_reserved[i], 0);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 0);
}

/* The speaker's frames without the silence around: left slot, checked equal on the right for mono. */
static size_t heard(int16_t *out, size_t max, bool mono)
{
    size_t n = 0;
    for (size_t i = 0; i + 1 < g_out_n && n < max; i += 2) {
        if (mono) CHECK_INT(g_out[i + 1], g_out[i]);
        if (g_out[i]) out[n++] = g_out[i];
    }
    return n;
}

static int16_t s_heard[SPEAKER], s_src[60000];

static void test_every_sample_is_played_once_in_order(void)
{
    static const struct { uint32_t rate, ch; } f[] = { { 8000, 1 }, { 44100, 2 }, { 48000, 1 }, { 22050, 2 } };
    for (size_t i = 0; i < sizeof s_src / sizeof s_src[0]; i++) s_src[i] = (int16_t)(i % 32000 + 1);
    for (unsigned k = 0; k < 4; k++) {
        g_out_n = 0;
        CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
        CHECK_INT(duneos_hal_i2s_open(&s_cfg), -EBUSY);
        CHECK_INT(duneos_hal_i2s_set_format(f[k].rate, f[k].ch), 0);
        CHECK((uint32_t)(rate_hz() + 0.5) == f[k].rate || !g_dma_tx);
        CHECK_INT(g_i2s.bck[1], 8);
        size_t total = 20000 * f[k].ch * 2, at = 0;
        unsigned seed = 7;
        while (at < total) {
            size_t len = (seed = seed * 1103515245u + 12345u) / 65536u % 2600u + 1u;
            len = (len + 3) & ~(size_t)3;
            if (len > total - at) len = total - at;
            int n = duneos_hal_i2s_write((uint8_t *)s_src + at, len);
            CHECK(n > 0 && (size_t)n <= duneos_hal_i2s_ring_bytes());
            if (n <= 0) break;
            at += (size_t)n;
            pass(seed % 3u ? 0 : 1000000);
        }
        CHECK_INT(duneos_hal_i2s_drain(), 0);
        size_t n = heard(s_heard, SPEAKER, f[k].ch == 1), bad = 0;
        CHECK_INT(n, 20000);
        for (size_t i = 0; i < n; i++) bad += s_heard[i] != s_src[i * f[k].ch];
        CHECK_INT(bad, 0);
        CHECK_INT(s.ring.late, 0);
        clean();
    }
}

static void test_a_late_writer_is_silence_and_never_old_samples(void)
{
    g_out_n = 0;
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
    int16_t a[240], b[240];
    for (int i = 0; i < 240; i++) { a[i] = (int16_t)(1000 + i); b[i] = (int16_t)(5000 + i); }
    CHECK_INT(duneos_hal_i2s_write(a, sizeof a), (int)sizeof a);
    pass(700000000);                         /* more than five turns of the ring */
    CHECK(s.ring.late > 10);
    CHECK_INT(duneos_hal_i2s_write(b, 200), 200);
    pass(700000000);                         /* a buffer left half full plays, then its rest is silence */
    CHECK_INT(duneos_hal_i2s_write(b + 100, 280), 280);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    size_t n = heard(s_heard, SPEAKER, true);
    CHECK_INT(n, 480);
    for (size_t i = 0; i < 240 && i < n; i++) CHECK_INT(s_heard[i], a[i]);
    for (size_t i = 0; i < 240 && 240 + i < n; i++) CHECK_INT(s_heard[240 + i], b[i]);
    clean();
}

/* The DMA is three quarters through the buffer the writer left half full. */
static void test_a_writer_caught_up_moves_to_the_next_buffer(void)
{
    g_out_n = 0;
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
    CHECK_INT(duneos_hal_i2s_write(s_src, 240), 240);
    pass(53500000);
    CHECK_INT(duneos_hal_i2s_write(s_src + 120, 240), 240);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    size_t n = heard(s_heard, SPEAKER, true);
    CHECK_INT(n, 240);
    for (size_t i = 0; i < n; i++) CHECK_INT(s_heard[i], s_src[i]);
    clean();
}

/* A flash write keeps the handler out for more than one buffer. */
static void test_a_handler_held_off_repeats_nothing(void)
{
    g_out_n = 0;
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
    CHECK_INT(duneos_hal_i2s_write(s_src, 1440), 1440);
    g_masked = true;
    pass(95000000);                          /* buffers 0 to 2 are over, one interrupt is pending */
    g_masked = false;
    pass(0);
    pass(600000000);
    size_t n = heard(s_heard, SPEAKER, true);
    CHECK_INT(n, 720);
    for (size_t i = 0; i < n; i++) CHECK_INT(s_heard[i], s_src[i]);
    clean();
}

static void test_drain_waits_for_the_last_sample_and_stop_for_none(void)
{
    g_out_n = 0;
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    CHECK_INT(duneos_hal_i2s_write(s_src, 1000), 1000);
    CHECK(heard(s_heard, SPEAKER, true) == 0);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    CHECK_INT(heard(s_heard, SPEAKER, true), 500);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    pass(600000000);
    CHECK_INT(s.ring.late, 0);                         /* an idle player is not a late one */
    g_out_n = 0;
    CHECK_INT(duneos_hal_i2s_write(s_src, 1900), 1900);
    CHECK_INT(duneos_hal_i2s_stop(), 0);
    size_t silent = g_out_n;
    pass(500000000);
    CHECK_INT(g_out_n, silent);
    CHECK_INT(heard(s_heard, SPEAKER, true), 0);
    CHECK_INT(duneos_hal_i2s_write(s_src + 100, 480), 480);
    CHECK_INT(duneos_hal_i2s_drain(), 0);
    CHECK_INT(heard(s_heard, SPEAKER, true), 240);     /* what was stopped is not played later */
    CHECK_INT(s_heard[0], s_src[100]);
    clean();
    CHECK_INT(duneos_hal_i2s_stop(), -EBADF);
    CHECK_INT(duneos_hal_i2s_write(s_src, 2), -EBADF);
    CHECK_INT(duneos_hal_i2s_set_format(8000, 1), -EBADF);
}

static void test_a_format_that_does_not_fit_leaves_the_old_one(void)
{
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), 0);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 1920);
    CHECK_INT(duneos_hal_i2s_set_format(8000, 3), -EINVAL);
    CHECK_INT(duneos_hal_i2s_set_format(400000, 1), -EINVAL);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 1920);
    CHECK_INT(duneos_hal_i2s_write(s_src, 4000), 1920);    /* never more than the ring */
    CHECK_INT(duneos_hal_i2s_set_format(16000, 2), 0);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 3840);
    g_fail_once = 3;
    CHECK_INT(duneos_hal_i2s_set_format(8000, 1), -ENOMEM);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 3840);            /* the old ring again, at the old rate */
    CHECK_INT(duneos_hal_i2s_write(s_src, 400), 400);
    CHECK((uint32_t)(rate_hz() + 0.5) == 16000);
    g_allocs_left = 2;                                       /* the ring, then no more */
    CHECK_INT(duneos_hal_i2s_set_format(16000, 1), -ENOMEM);
    CHECK_INT(duneos_hal_i2s_ring_bytes(), 0);               /* the rollback did not fit either */
    CHECK_INT(duneos_hal_i2s_write(s_src, 4), -EIO);
    CHECK_INT(duneos_hal_i2s_set_format(16000, 1), -EIO);
    CHECK_INT(duneos_hal_i2s_start(), -EIO);
    g_allocs_left = -1;
    clean();
}

static void test_an_open_that_fails_takes_nothing(void)
{
    g_free = 6000;
    CHECK_INT(duneos_hal_i2s_open(&s_cfg), -ENOMEM);
    g_free = 100000;
    for (int n = 0; n < 7; n++) {
        g_allocs_left = n < 5 ? n : 5;
        if (n == 6) { g_allocs_left = -1; g_no_channel = true; }
        CHECK_INT(duneos_hal_i2s_open(&s_cfg), n == 6 ? -EBUSY : -ENOMEM);
        g_no_channel = false;
        clean();
    }
    g_allocs_left = -1;
    duneos_hal_i2s_config_t bad = s_cfg;
    bad.channels = 3;
    CHECK_INT(duneos_hal_i2s_open(&bad), -EINVAL);
    clean();
}

static void test_a_recorder_gets_every_sample_and_counts_what_it_missed(void)
{
    for (uint32_t ch = 1; ch <= 2; ch++) {
        duneos_hal_i2s_config_t cfg = s_cfg;
        cfg.rate_hz = 16000; cfg.channels = ch;
        g_mic = 1;
        CHECK_INT(duneos_hal_i2s_open_capture(&cfg), 0);
        CHECK_INT(duneos_hal_i2s_write(s_src, 4), -EBADF);
        CHECK_INT(duneos_hal_i2s_start(), 0);
        CHECK_INT(g_i2s.eof_num, 960);
        int16_t want = 1, buf[1200];
        size_t frames = 0;
        while (frames < 10000) {
            int n = duneos_hal_i2s_read(buf, 1000 + frames % 800 * 2);
            CHECK(n > 0);
            if (n <= 0) break;
            for (size_t i = 0; i < (size_t)n / 2; i += ch, frames++, want++) {
                CHECK_INT(buf[i], want);
                if (ch == 2) CHECK_INT(buf[i + 1], -want);
            }
        }
        CHECK_INT(s.ring.late, 0);
        pass(500000000);
        CHECK(s.ring.late > 0);
        CHECK(duneos_hal_i2s_read(buf, 960) > 0);
        CHECK(buf[0] > want);
        CHECK_INT(duneos_hal_i2s_drain(), 0);
        clean();
    }
}

static void test_the_divider(void)
{
    ll_i2s_div_t d;
    CHECK_INT(ll_i2s_divider(160000000, 48000 * 256, 256, 512, &d), 0);
    CHECK_INT(d.integer, 13); CHECK_INT(d.numerator, 1); CHECK_INT(d.denominator, 48);
    CHECK_INT(ll_i2s_divider(40000000, 44100 * 256, 256, 512, &d), 0);
    CHECK_INT(d.integer, 3); CHECK_INT(d.numerator, 271); CHECK_INT(d.denominator, 499);
    CHECK_INT(ll_i2s_divider(160000000, 80000000, 256, 512, &d), 0);
    CHECK_INT(d.integer, 2); CHECK_INT(d.numerator, 0); CHECK_INT(d.denominator, 1);
    CHECK_INT(ll_i2s_divider(160000000, 80000001, 256, 512, &d), -1);
    CHECK_INT(ll_i2s_divider(160000000, 0, 256, 512, &d), -1);
    CHECK_INT(ll_i2s_divider(160000000, 625000, 256, 512, &d), -1);
    for (uint32_t r = 8000; r <= 48000; r += 7) {
        CHECK_INT(ll_i2s_divider(160000000, r * 256, 256, 512, &d), 0);
        double got = 160000000.0 / (d.integer + (double)d.numerator / d.denominator), want = r * 256.0;
        CHECK((got - want) / want < 60e-6 && (want - got) / want < 60e-6);
        CHECK(d.denominator < 512 && (d.numerator < d.denominator || d.numerator == 0));
    }
}

int main(void)
{
    test_every_sample_is_played_once_in_order();
    test_a_late_writer_is_silence_and_never_old_samples();
    test_a_writer_caught_up_moves_to_the_next_buffer();
    test_a_handler_held_off_repeats_nothing();
    test_drain_waits_for_the_last_sample_and_stop_for_none();
    test_a_format_that_does_not_fit_leaves_the_old_one();
    test_an_open_that_fails_takes_nothing();
    test_a_recorder_gets_every_sample_and_counts_what_it_missed();
    test_the_divider();
    return t_report("test_hal_ll_i2s");
}
