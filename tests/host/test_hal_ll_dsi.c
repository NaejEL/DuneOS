/*
 * The shipped hal_dsi_display.c and ll_ppa.c over a model of the ESP32-P4's display path: the packets the
 * panel gets, the numbers of the link, which buffer is on screen, what an operation of the accelerator asks,
 * and everything taken given back whatever fails. fake_dsi/ stands for ESP-IDF's headers.
 */
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#include "hal_dsi_display.c"
#undef TAG
#undef HOST
#undef UNCACHED
#undef LINE
#define s_events  ppa_events
#define TAG       PPA_TAG
#include "ll_ppa.c"

/* ----- the model ----- */

dsi_host_dev_t g_host;
int g_gates;
uint32_t g_pixel_div, g_host_line[4], g_brg_line[4], g_brg_bits, g_escape_div, g_head, g_dma_events;
bool g_pll_locks, g_phy_on, g_phy_is_addr, g_video_mode, g_brg_on, g_brg_intr, g_dma_runs, g_2d_stuck;
uint8_t g_phy[256][2], g_phy_bus;
uintptr_t g_from_desc, g_to_desc;
uint32_t g_2d_events, g_2d_intr;
int g_2d_resets, g_2d_started, g_srm_resets;
struct srm_regs g_srm;
const soc_mipi_dsi_phy_pll_freq_range_t soc_mipi_dsi_phy_pll_ranges[] = { { 450, 499, 0x16 }, { 500, 549, 0x07 }, { 1000, 1049, 0x2A } };
const size_t num_of_soc_mipi_dsi_phy_pll_ranges = 3;

static struct { const char *what; int on; } g_gate[8];
static int   g_clocks[4], g_intrs, g_ldos, g_sems, g_mutexes, g_blocks, g_locked;
static int   g_fail_at, g_step;            /* the n-th thing asked for is refused */
static intr_handler_t g_isr[4];
static int   g_isr_flags[4];
static int   g_sem_count[2];
static uint64_t g_now;
static _Alignas(64) uint8_t g_arena[4u << 20];
static size_t g_arena_at;

static bool refused(void) { return ++g_step == g_fail_at; }
#define ESP_REFUSED 0x101                   /* what ESP-IDF answers: positive, so a caller that lets it through is seen */
static bool is_an_errno(int rc) { return rc == -EIO || rc == -ENOMEM; }
void klog_write(char level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; CHECK(!g_locked); }
void fake_gate(const char *what, bool on)
{
    CHECK_INT(g_gates, 1);
    for (int i = 0; i < 8; i++)
        if (!g_gate[i].what || !strcmp(g_gate[i].what, what)) { g_gate[i].what = what; g_gate[i].on = on; return; }
}
static int gates_on(void) { int n = 0; for (int i = 0; i < 8; i++) n += g_gate[i].on; return n; }
uint32_t ll_clk_src_hz(int src, bool exact) { (void)exact; return src == MIPI_DSI_DPI_CLK_SRC_DEFAULT ? 240000000u : 20000000u; }
bool ll_clk_src_enable(int src)  { g_clocks[src]++; return true; }
void ll_clk_src_disable(int src) { g_clocks[src]--; }
bool ll_cache_forget(void *p, size_t n) { CHECK(((uintptr_t)p & 63u) == 0); (void)n; return !refused(); }
static uintptr_t g_dropped; static size_t g_dropped_len;
bool ll_cache_drop(void *p, size_t n) { CHECK((((uintptr_t)p | n) & 63u) == 0); g_dropped = (uintptr_t)p; g_dropped_len = n; return true; }
static uintptr_t g_written; static size_t g_written_len;
void ll_cache_write_back(const void *p, size_t n) { g_written = (uintptr_t)p; g_written_len = n; }
esp_err_t ll_intr_alloc(int source, int flags, intr_handler_t fn, void *arg, intr_handle_t *h)
{
    CHECK(!arg);
    if (refused()) return ESP_REFUSED;
    g_isr[source] = fn; g_isr_flags[source] = flags; g_intrs++;
    *h = (intr_handle_t)&g_isr[source];
    return ESP_OK;
}
esp_err_t ll_intr_free(intr_handle_t h) { *(intr_handler_t *)h = NULL; g_intrs--; return ESP_OK; }
esp_err_t esp_ldo_acquire_channel(const esp_ldo_channel_config_t *c, esp_ldo_channel_handle_t *h)
{
    CHECK(c->chan_id == 3 && c->voltage_mv == 2500);
    if (refused()) return ESP_REFUSED;
    g_ldos++; *h = (esp_ldo_channel_handle_t)&g_ldos; return ESP_OK;
}
esp_err_t esp_ldo_release_channel(esp_ldo_channel_handle_t h) { CHECK(h != NULL); g_ldos--; return ESP_OK; }
void *osal_mem_aligned_alloc(size_t align, size_t n, uint32_t f)
{
    CHECK(align == 64 && (f == OSAL_MEM_DMA || f == OSAL_MEM_EXTERNAL));
    if (refused()) return NULL;
    void *p = &g_arena[g_arena_at];
    g_arena_at += (n + 63u) & ~(size_t)63u;
    CHECK(g_arena_at <= sizeof g_arena);
    g_blocks++;
    return p;
}
void osal_mem_free(void *p) { if (p) g_blocks--; }
osal_sem_t osal_sem_create_binary(void) { if (refused()) return NULL; return (osal_sem_t)&g_sem_count[g_sems++]; }
void osal_sem_destroy(osal_sem_t x) { *(int *)x = 0; g_sems--; }
int osal_sem_give_from_isr(osal_sem_t x, bool *w) { CHECK(!g_locked); *(int *)x = 1; *w = true; return 0; }
void osal_yield_from_isr(bool w) { (void)w; }
osal_mutex_t osal_mutex_create(void) { if (refused()) return NULL; g_mutexes++; return (osal_mutex_t)&g_mutexes; }
void osal_mutex_destroy(osal_mutex_t m) { (void)m; g_mutexes--; }
int osal_mutex_lock(osal_mutex_t m) { (void)m; return 0; }
int osal_mutex_unlock(osal_mutex_t m) { (void)m; return 0; }
void osal_critical_enter(osal_spinlock_t *l) { CHECK(l == &s_lock && !g_locked); g_locked = 1; }
void osal_critical_exit(osal_spinlock_t *l)  { CHECK(l == &s_lock && g_locked); g_locked = 0; }
void osal_critical_enter_isr(osal_spinlock_t *l) { osal_critical_enter(l); }
void osal_critical_exit_isr(osal_spinlock_t *l)  { osal_critical_exit(l); }
void duneos_hal_delay_us(uint32_t us) { g_now += us; }

/* the scan-out: the DMA takes a descriptor's mark, sends the buffer, and tells */
static const uint16_t *g_on_screen;
static int g_frames_at_wait;            /* frames the hardware finishes while a task waits */
void fake_dma_start(bool on)
{
    g_dma_runs = on;
    if (!on) return;
    dw_gdma_link_list_item_t *i = (dw_gdma_link_list_item_t *)(uintptr_t)g_head;
    CHECK(i->valid && i->words == s.bytes / 8u);
    i->valid = false;
    g_on_screen = (const uint16_t *)i->src;
}
static void frame_ends(void)
{
    CHECK(g_dma_runs);
    g_dma_runs = false;
    g_dma_events = DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE;
    g_isr[ETS_DW_GDMA_INTR_SOURCE](NULL);
    CHECK(g_dma_runs);
}
static bool g_srm_ends = true;
static uint32_t g_srm_event = DMA2D_LL_EVENT_RX_SUC_EOF;
void fake_srm_start(void)
{
    CHECK_INT(g_2d_started, 3);
    CHECK(g_2d_intr & DMA2D_LL_EVENT_RX_SUC_EOF);
    g_2d_started = 0;
    if (g_srm_ends) { g_2d_events = g_srm_event; g_isr[ETS_DMA2D_IN_CH1_INTR_SOURCE](NULL); }
}
void osal_delay_ms(uint32_t ms)
{
    g_now += ms * 1000u;
    if (g_frames_at_wait > 0) { g_frames_at_wait--; frame_ends(); }
}
int osal_sem_take(osal_sem_t x, uint32_t ms)
{
    if (*(int *)x == 0) { g_now += ms * 1000u; return -ETIMEDOUT; }
    *(int *)x = 0;
    return 0;
}

/* the packets */
static uint32_t g_words[64]; static int g_nwords, g_ncmds; static struct { int type; uint32_t value; } g_cmd[8];
static bool g_full, g_read_dead; static uint32_t g_answer[2]; static int g_answers;
void fake_phy_clock(int level)
{
    static uint8_t reg;
    if (!level) return;
    if (g_phy_is_addr) { reg = g_phy_bus; g_phy_is_addr = false; }
    else g_phy[reg][reg == 0x18 && (g_phy_bus & 0x80)] = g_phy_bus;
}
bool mipi_dsi_host_ll_gen_is_cmd_fifo_full(dsi_host_dev_t *d)   { (void)d; return g_full; }
bool mipi_dsi_host_ll_gen_is_write_fifo_full(dsi_host_dev_t *d) { (void)d; return g_full; }
bool mipi_dsi_host_ll_gen_is_read_cmd_busy(dsi_host_dev_t *d)   { (void)d; return g_read_dead; }
bool mipi_dsi_host_ll_gen_is_read_fifo_empty(dsi_host_dev_t *d) { (void)d; return g_answers == 0; }
static bool g_lp_timeout;
bool mipi_dsi_host_ll_is_lp_rx_timeout(dsi_host_dev_t *d) { (void)d; return g_lp_timeout; }
uint32_t mipi_dsi_host_ll_gen_read_payload_fifo(dsi_host_dev_t *d) { (void)d; return g_answer[--g_answers]; }
void mipi_dsi_host_ll_gen_write_payload_fifo(dsi_host_dev_t *d, uint32_t w) { (void)d; g_words[g_nwords++] = w; }
void mipi_dsi_host_ll_gen_set_packet_header(dsi_host_dev_t *d, uint8_t vc, mipi_dsi_data_type_t t, uint8_t msb, uint8_t lsb)
{
    (void)d; CHECK_INT(vc, 0);
    g_cmd[g_ncmds].type = (int)t; g_cmd[g_ncmds++].value = (uint32_t)msb << 8 | lsb;
}

static const duneos_hal_dsi_cfg_t GUITION = {
    .panel_w = 480, .panel_h = 800, .lanes = 2, .num_fbs = 2, .lane_mbps = 500, .dpi_clock_hz = 34000000,
    .hsync_pulse = 12, .hsync_back = 42, .hsync_front = 42, .vsync_pulse = 2, .vsync_back = 8, .vsync_front = 166,
    .ldo_chan = 3, .ldo_mv = 2500,
};

static void nothing_held(void)
{
    CHECK(gates_on() == 0 && !g_intrs && !g_ldos && !g_sems && !g_mutexes && !g_blocks && !g_gates);
    for (int i = 0; i < 4; i++) CHECK_INT(g_clocks[i], 0);
    CHECK(!g_phy_on && !g_brg_on && !g_dma_runs);
}
static void fresh(void) { g_fail_at = g_step = 0; g_arena_at = 0; g_pll_locks = true; g_nwords = g_ncmds = 0; g_full = false; }

/* ----- the link and the video ----- */

static void test_the_numbers_of_the_link(void)
{
    fresh();
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    /* 500 Mbit/s from 20 MHz: 50 / 2. */
    CHECK_INT(g_phy[0x17][0], 1);
    CHECK_INT((g_phy[0x18][1] & 0xF) << 5 | (g_phy[0x18][0] & 0x1F), 50 - 1);
    CHECK_INT(g_phy[0x44][0], 0x07 << 1);
    CHECK_INT(g_phy[0x22][0], 0x80);
    /* 240 MHz by 7 is 34.29 MHz: the front porch grows by 5 pixels to keep the rate. */
    CHECK_INT(g_pixel_div, 7);
    CHECK(g_brg_line[0] == 12 && g_brg_line[1] == 42 && g_brg_line[2] == 480 && g_brg_line[3] == 47);
    CHECK(g_host_line[0] == 22 && g_host_line[1] == 77 && g_host_line[2] == 883 && g_host_line[3] == 77);
    CHECK(g_brg_bits == 480u * 800u * 16u && g_escape_div == 3);
    CHECK(g_isr_flags[ETS_DW_GDMA_INTR_SOURCE] & ESP_INTR_FLAG_IRAM);
    CHECK(!(g_isr_flags[ETS_DSI_BRIDGE_INTR_SOURCE] & ESP_INTR_FLAG_IRAM));
    CHECK_INT(duneos_hal_dsi_open(&GUITION), -EINVAL);
    duneos_hal_dsi_close();
    nothing_held();
}

static void test_whatever_fails_nothing_is_kept(void)
{
    fresh();
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    const int steps = g_step;
    duneos_hal_dsi_close();
    CHECK(steps > 8);
    for (int n = 1; n < steps; n++) {
        fresh();
        g_fail_at = n;
        CHECK(is_an_errno(duneos_hal_dsi_open(&GUITION)));
        nothing_held();
    }
    fresh();
    g_fail_at = steps;                                  /* the last one is the accelerator's: not needed */
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    CHECK_INT(duneos_hal_dsi_has_rotator(), 0);
    duneos_hal_dsi_close();
    fresh();
    g_pll_locks = false;
    uint64_t t0 = g_now;
    CHECK_INT(duneos_hal_dsi_open(&GUITION), -ETIMEDOUT);
    CHECK(g_now - t0 <= 101000);
    nothing_held();
    duneos_hal_dsi_cfg_t bad = GUITION;
    bad.lanes = 3;
    fresh();
    CHECK_INT(duneos_hal_dsi_open(&bad), -EINVAL);
    bad = GUITION;
    bad.dpi_clock_hz = 0;
    CHECK_INT(duneos_hal_dsi_open(&bad), -EINVAL);
    bad.dpi_clock_hz = 500000;                          /* no divider goes that low */
    CHECK_INT(duneos_hal_dsi_open(&bad), -EINVAL);
    nothing_held();
}

static void test_packets(void)
{
    fresh();
    CHECK_INT(duneos_hal_dsi_cmd(0x11, NULL, 0), -ENODEV);
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    static const uint8_t p[] = { 0x77, 0x01, 0x00, 0x00, 0x13, 0xAA };
    CHECK_INT(duneos_hal_dsi_cmd(0x11, NULL, 0), 0);
    CHECK_INT(duneos_hal_dsi_cmd(0x3A, p, 1), 0);
    CHECK(g_cmd[0].type == 0x05 && g_cmd[0].value == 0x11);
    CHECK(g_cmd[1].type == 0x15 && g_cmd[1].value == 0x773A && g_nwords == 0);
    CHECK_INT(duneos_hal_dsi_cmd(0xFF, p, 2), 0);
    CHECK(g_nwords == 1 && g_words[0] == 0x0177FF && g_cmd[2].type == 0x39 && g_cmd[2].value == 3);
    CHECK_INT(duneos_hal_dsi_cmd(0xFF, p, 5), 0);
    CHECK(g_nwords == 3 && g_words[1] == 0x000177FF && g_words[2] == 0x1300 && g_cmd[3].value == 6);
    CHECK_INT(duneos_hal_dsi_cmd(0xFF, p, 3), 0);       /* a packet of four bytes is one word */
    CHECK(g_nwords == 4 && g_words[3] == 0x000177FF && g_cmd[4].value == 4);
    CHECK_INT(duneos_hal_dsi_cmd(0xFF, NULL, 3), -EINVAL);
    g_full = true;
    uint64_t t0 = g_now;
    CHECK_INT(duneos_hal_dsi_cmd(0xFF, p, 5), -ETIMEDOUT);
    CHECK_INT(duneos_hal_dsi_cmd(0x11, NULL, 0), -ETIMEDOUT);
    CHECK(g_now - t0 < 50000);
    g_full = false;

    uint8_t got[5] = { 0 };
    g_ncmds = 0;
    g_answer[1] = 0x44332211; g_answer[0] = 0x88776655; g_answers = 2;
    CHECK_INT(duneos_hal_dsi_read(0x0A, got, 5), 0);
    CHECK(g_cmd[0].type == 0x37 && g_cmd[0].value == 5 && g_cmd[1].type == 0x06 && g_cmd[1].value == 0x0A);
    CHECK(got[0] == 0x11 && got[3] == 0x44 && got[4] == 0x55 && g_answers == 0);
    g_ncmds = 0;
    CHECK_INT(duneos_hal_dsi_read(0x0A, got, 1), -ETIMEDOUT);
    g_read_dead = g_lp_timeout = true;                  /* the host gives up before we do */
    t0 = g_now;
    CHECK_INT(duneos_hal_dsi_read(0x0A, got, 1), -ETIMEDOUT);
    CHECK(g_now - t0 < 100);
    g_read_dead = g_lp_timeout = false;
    CHECK_INT(duneos_hal_dsi_start(), 0);
    CHECK_INT(duneos_hal_dsi_read(0x0A, got, 1), -EBUSY);
    duneos_hal_dsi_close();
    nothing_held();
}

/* ----- the buffers ----- */

static void test_a_swap_is_at_a_frames_edge(void)
{
    fresh();
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    size_t bytes = 0;
    uint16_t *a = duneos_hal_dsi_scanout(&bytes), *b = duneos_hal_dsi_framebuffer(1, NULL);
    CHECK(a && b && bytes == 768000 && !duneos_hal_dsi_framebuffer(2, NULL));
    CHECK_INT(duneos_hal_dsi_flip_begin(1, 0, 800), -ENODEV);
    a[0] = 0xAAAA;
    b[0] = 0xBBBB;
    CHECK_INT(duneos_hal_dsi_start(), 0);
    CHECK(g_on_screen == a && g_video_mode && g_brg_intr);
    frame_ends();
    frame_ends();
    CHECK(g_on_screen == a && duneos_hal_dsi_frames() == 2);
    /* The two edges before the question do not answer it. */
    CHECK_INT(duneos_hal_dsi_flip_begin(1, 100, 10), 0);
    CHECK(g_written == (uintptr_t)&b[100 * 480] && g_written_len == 10 * 480 * 2);
    CHECK(g_on_screen == a);
    g_frames_at_wait = 1;
    CHECK_INT(duneos_hal_dsi_flip_wait(), 0);
    CHECK(g_on_screen == b && duneos_hal_dsi_frames() == 3);
    CHECK_INT(duneos_hal_dsi_flip_wait(), 0);           /* already there */
    /* The edge fell before the wait began. */
    CHECK_INT(duneos_hal_dsi_flip_begin(0, 0, 800), 0);
    frame_ends();
    CHECK(g_on_screen == a);
    CHECK_INT(duneos_hal_dsi_flip_wait(), 0);
    CHECK_INT(duneos_hal_dsi_flip_begin(1, 0, 800), 0);
    uint64_t t0 = g_now;
    CHECK_INT(duneos_hal_dsi_flip_wait(), -ETIMEDOUT);  /* the panel's clock stopped */
    CHECK(g_now - t0 <= 101000);
    CHECK_INT(duneos_hal_dsi_flip_begin(1, 800, 1), -EINVAL);
    CHECK_INT(duneos_hal_dsi_flip_begin(1, 790, 100), 0);
    CHECK_INT(g_written_len, 10 * 480 * 2);
    CHECK(a[0] == 0xAAAA && b[0] == 0xBBBB);            /* every swap showed the other buffer, none copied it */
    /* Starved: one interrupt for each frame. */
    g_isr[ETS_DSI_BRIDGE_INTR_SOURCE](NULL);
    CHECK(s_starved == 1 && !g_brg_intr);
    frame_ends();
    CHECK(g_brg_intr);
    duneos_hal_dsi_close();
    nothing_held();
}

/* ----- the accelerator ----- */

static ll_ppa_srm_t square(void *in, void *out)
{
    return (ll_ppa_srm_t){
        .in = { .pic = in, .pic_w = 800, .pic_h = 480, .x = 10, .y = 20, .w = 200, .h = 100, .format = PPA_SRM_COLOR_MODE_RGB565 },
        .out = { .pic = out, .bytes = 768000, .pic_w = 480, .pic_h = 800, .x = 5, .y = 7, .format = PPA_SRM_COLOR_MODE_RGB565 },
        .scale_x = LL_PPA_ONE, .scale_y = LL_PPA_ONE,
    };
}

static void test_what_fits(void)
{
    static _Alignas(64) uint8_t px[1];
    ll_ppa_srm_t o = square(px, px);
    uint32_t w, h;
    CHECK(ll_ppa_fit(&o, 64, &w, &h) == 0 && w == 200 && h == 100);
    o.quarter_turns = 1;
    CHECK(ll_ppa_fit(&o, 64, &w, &h) == 0 && w == 100 && h == 200);
    o.scale_x = 24; o.scale_y = 8;                      /* 1.5 along, 0.5 across, then turned */
    CHECK(ll_ppa_fit(&o, 64, &w, &h) == 0 && w == 50 && h == 300);
    static const struct { size_t at; uint16_t value; } bad[] = {
        { offsetof(ll_ppa_srm_t, in.w), 0 }, { offsetof(ll_ppa_srm_t, in.w), 791 }, { offsetof(ll_ppa_srm_t, in.y), 381 },
        { offsetof(ll_ppa_srm_t, in.pic_w), 0x4000 }, { offsetof(ll_ppa_srm_t, out.x), 281 },
        { offsetof(ll_ppa_srm_t, out.y), 701 }, { offsetof(ll_ppa_srm_t, scale_x), 0 },
        { offsetof(ll_ppa_srm_t, scale_y), 0x1000 }, { offsetof(ll_ppa_srm_t, out.pic_h), 801 },
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        o = square(px, px);
        CHECK_INT(ll_ppa_fit(&o, 64, &w, &h), 0);
        memcpy((char *)&o + bad[i].at, &bad[i].value, 2);
        CHECK_INT(ll_ppa_fit(&o, 64, &w, &h), -EINVAL);
    }
    o = square(px, px + 2);
    CHECK_INT(ll_ppa_fit(&o, 64, &w, &h), -EINVAL);
    o = square(px, px);
    o.in.format = PPA_SRM_COLOR_MODE_YUV420;
    CHECK_INT(ll_ppa_fit(&o, 64, &w, &h), -EINVAL);
}

/* ESP-IDF 6.1.1's rule, in its own words (ppa_srm.c), against ours. */
static bool idf_bypass(const ll_ppa_srm_t *o)
{
    uint32_t bw = o->in.w, bh = o->in.h, xi = o->scale_x / 16, xf = o->scale_x % 16, yi = o->scale_y / 16, yf = o->scale_y % 16;
    if (o->quarter_turns & 1) { uint32_t t = bw; bw = bh; bh = t; t = xi; xi = yi; yi = t; t = xf; xf = yf; yf = t; }
    uint32_t w_out = bw * xi + bw * xf / 16, div = o->out.format == PPA_SRM_COLOR_MODE_RGB565 ? 64 : 32;
    uint32_t w_left = w_out % div; w_left = w_left == 0 ? div : w_left;
    uint32_t h_in_left = bh % 16; h_in_left = h_in_left == 0 ? 16 : h_in_left;
    uint32_t h_left = h_in_left * yi + h_in_left * yf / 16;
    return (w_out > div || bh > 16) && w_left * h_left * ll_ppa_bits(o->out.format) < 12 * 128;
}
static void test_the_erratum(void)
{
    ll_ppa_srm_t o = square(NULL, NULL);
    int plain = 0;
    for (uint16_t w = 1; w < 150; w++)
        for (uint16_t h = 1; h < 70; h++)
            for (int k = 0; k < 12; k++) {
                static const uint16_t scales[] = { 16, 7, 40 };
                o.in.w = w; o.in.h = h; o.quarter_turns = k & 1; o.scale_x = scales[k / 4]; o.scale_y = scales[(k / 2) % 3];
                o.out.format = k & 2 ? PPA_SRM_COLOR_MODE_ARGB8888 : PPA_SRM_COLOR_MODE_RGB565;
                CHECK(ll_ppa_last_piece_is_lost(&o) == idf_bypass(&o));
                plain += idf_bypass(&o);
            }
    CHECK(plain > 1000);
}

static void test_a_rotation(void)
{
    static _Alignas(64) uint16_t shadow[800 * 480];
    fresh();
    CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
    const int intrs = g_intrs, blocks = g_blocks;
    CHECK_INT(duneos_hal_dsi_has_rotator(), 1);
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 10, 20, 200, 100, 5, 7, 45), -EINVAL);
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 10, 20, 200, 100, 400, 7, 90), -EINVAL);
    CHECK(g_intrs == intrs && g_blocks == blocks);      /* a board that never turns its picture pays nothing */
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 10, 20, 200, 100, 5, 7, 90), 0);
    CHECK(g_srm.turn == PPA_SRM_ROTATION_ANGLE_90 && g_srm.xi == 1 && g_srm.xf == 0 && g_srm.yi == 1 && !g_srm.mx);
    const dma2d_descriptor_t *to = (void *)g_to_desc, *from = (void *)g_from_desc;
    CHECK(to->buffer == shadow && to->ha_length == 800 && to->va_size == 480 && to->x == 10 && to->y == 20 &&
          to->hb_length == 200 && to->vb_size == 100 && to->dma2d_en && to->suc_eof && !to->next);
    CHECK(from->buffer == s.fb[0] && from->ha_length == 480 && from->va_size == 800 && from->x == 5 && from->y == 7 &&
          from->hb_length && from->vb_size);
    /* The rows of the result, on whole lines. */
    const uintptr_t row = (uintptr_t)s.fb[0] + 7u * 960u;
    CHECK(g_dropped <= row && g_dropped + g_dropped_len >= row + 200u * 960u && g_dropped_len <= 200u * 960u + 128u);
    CHECK_INT(g_2d_intr, 0);
    /* An operation that never ends: an error in time, and the next one works. */
    const int resets = g_2d_resets;
    g_srm_ends = false;
    uint64_t t0 = g_now;
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 270), -ETIMEDOUT);
    CHECK(g_now - t0 <= 100000 && g_2d_resets == resets + 2);
    g_srm_ends = true;
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 270), 0);
    CHECK_INT(g_srm.turn, PPA_SRM_ROTATION_ANGLE_270);
    g_srm_event = DMA2D_LL_EVENT_RX_DESC_ERROR;
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 270), -EIO);
    g_srm_event = DMA2D_LL_EVENT_RX_SUC_EOF;
    g_2d_stuck = true;
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 270), -EIO);
    g_2d_stuck = false;
    CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 270), 0);
    duneos_hal_dsi_close();
    nothing_held();
    /* Whatever the engine's opening lacks. */
    for (int n = 1; n <= 4; n++) {
        fresh();
        CHECK_INT(duneos_hal_dsi_open(&GUITION), 0);
        g_step = 0;
        g_fail_at = n;
        CHECK(is_an_errno(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 90)));
        g_fail_at = 0;
        CHECK_INT(duneos_hal_dsi_rotate(shadow, 800, 480, 0, 0, 800, 480, 0, 0, 90), 0);
        duneos_hal_dsi_close();
        nothing_held();
    }
}

int main(void)
{
    test_the_numbers_of_the_link();
    test_whatever_fails_nothing_is_kept();
    test_packets();
    test_a_swap_is_at_a_frames_edge();
    test_what_fits();
    test_the_erratum();
    test_a_rotation();
    return t_report("test_hal_ll_dsi");
}
