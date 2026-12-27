/*
 * Comparison probe of the MIPI-DSI display and of the pixel accelerator (chosen at configure time, see
 * arch.cmake): never in a shipped image. It works through duneos/hal_dsi_display.h, so the same file measures
 * hal_dsi_display.c with ll_ppa.c, and ESP-IDF's drivers; it also asks the host, the bridge and the panel for
 * the errors they saw. The panel shows a few test pictures and blinks when it is asked.
 */
#include "duneos/driver_init.h"
#include "duneos/hal_dsi_display.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"

#include "board_config.h"
#include "esp_cache.h"
#include "hal/mipi_dsi_host_ll.h"
#include "soc/mipi_dsi_bridge_struct.h"
#include "soc/mipi_dsi_host_struct.h"

#include <stdint.h>
#include <stdio.h>

static const char *TAG = "duneos/dsi_probe";

#define START_MS  9000u         /* the services are up and the launcher has drawn */
#define STACK     4096u
#define FLIPS     60
#define ROTATIONS 8
#define LATER     6
#define LATER_MS  10000u
#define ALIGN     128u

static osal_mem_info_t mem(void)
{
    osal_mem_info_t m;
    osal_mem_info(OSAL_MEM_INTERNAL, &m);
    return m;
}

static void registers(const char *name, const volatile void *base, size_t words)
{
    const volatile uint32_t *r = base;
    char line[160];
    for (size_t at = 0; at < words; at += 8) {
        size_t n = 0;
        for (size_t i = at; i < at + 8 && i < words; i++)
            n += (size_t)snprintf(line + n, sizeof(line) - n, " %08x", (unsigned)r[i]);
        klog_i(TAG, "%s %03x:%s", name, (unsigned)(at * 4), line);
    }
}

/* ----- the errors, as each end of the link counts them ----- */

#define ANSWER_MS        20
#define PANEL_ERRORS     0x05       /* RDNUMED: what the panel found wrong on the link since the last time */
#define PANEL_POWER      0x0A
#define PANEL_PIXELS     0x0C
#define PANEL_SELF_CHECK 0x0F
#define FIFO_STARVED     (1u << 19) /* dpi_buff_pld_under */

/* One byte from the panel. The host has to leave the video for it: the picture is lost for a few frames. */
static int panel_ask(uint8_t what)
{
    dsi_host_dev_t *host = MIPI_DSI_LL_GET_HOST(0);
    int answer = -1;
    mipi_dsi_host_ll_enable_video_mode(host, false);
    osal_delay_ms(ANSWER_MS);
    mipi_dsi_host_ll_enable_bta(host, true);
    mipi_dsi_host_ll_gen_set_rx_vcid(host, 0);
    mipi_dsi_host_ll_gen_set_packet_header(host, 0, MIPI_DSI_DT_SET_MAXIMUM_RETURN_PKT, 0, 1);
    mipi_dsi_host_ll_gen_set_packet_header(host, 0, MIPI_DSI_DT_DCS_READ_0, 0, what);
    osal_delay_ms(ANSWER_MS);
    while (!mipi_dsi_host_ll_gen_is_read_fifo_empty(host))
        answer = (int)(mipi_dsi_host_ll_gen_read_payload_fifo(host) & 0xFFu);
    mipi_dsi_host_ll_enable_video_mode(host, true);
    return answer;
}

/* The host's words clear when they are read, so the second read is for the time in between. */
static void errors(const char *when, uint32_t ms)
{
    (void)MIPI_DSI_HOST.int_st0.val;
    (void)MIPI_DSI_HOST.int_st1.val;
    osal_delay_ms(ms);
    uint32_t link = MIPI_DSI_HOST.int_st0.val, packets = MIPI_DSI_HOST.int_st1.val;
    klog_i(TAG, "errors %s, %u ms: link %08x packets %08x phy %08x bridge %08x %s", when, (unsigned)ms, (unsigned)link,
           (unsigned)packets, (unsigned)MIPI_DSI_HOST.phy_status.val, (unsigned)MIPI_DSI_BRIDGE.int_raw.val,
           link == 0 && !(packets & FIFO_STARVED) ? "ok" : "FAIL");
}

static void panel(const char *when)
{
    int bad = panel_ask(PANEL_ERRORS), power = panel_ask(PANEL_POWER), pixels = panel_ask(PANEL_PIXELS);
    int check = panel_ask(PANEL_SELF_CHECK);
    osal_delay_ms(100);
    klog_i(TAG, "panel %s: %d errors on the link, power 0x%02x, pixels 0x%02x, self check 0x%02x", when, bad,
           (unsigned)power, (unsigned)pixels, (unsigned)check);
}

static uint32_t hertz_x100(uint32_t ms)
{
    uint32_t f0 = duneos_hal_dsi_frames();
    uint64_t t0 = duneos_hal_monotonic_us();
    osal_delay_ms(ms);
    uint64_t us = duneos_hal_monotonic_us() - t0;
    return (uint32_t)((uint64_t)(duneos_hal_dsi_frames() - f0) * 100000000ull / us);
}

/* The two buffers are the driver's: what is drawn here stays until the next thing the launcher draws. */
static void flips(uint16_t w, uint16_t h)
{
    if (!duneos_hal_dsi_framebuffer(1, NULL)) {
        klog_i(TAG, "flips: one buffer ok");
        return;
    }
    uint32_t f0 = duneos_hal_dsi_frames(), longest = 0;
    uint64_t t0 = duneos_hal_monotonic_us();
    int bad = 0;
    for (int i = 0; i < FLIPS; i++) {
        uint64_t t = duneos_hal_monotonic_us();
        bad += duneos_hal_dsi_flip_begin((unsigned)i & 1u, 0, h) != 0;
        bad += duneos_hal_dsi_flip_wait() != 0;
        uint32_t took = (uint32_t)(duneos_hal_monotonic_us() - t);
        if (took > longest) longest = took;
    }
    uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0), frames = duneos_hal_dsi_frames() - f0;
    klog_i(TAG, "flips: %d of %ux%u in %u us, %u frames, the longest %u us, %d refused %s", FLIPS, w, h, (unsigned)us,
           (unsigned)frames, (unsigned)longest, bad, !bad && frames >= FLIPS && frames <= FLIPS + 2 ? "ok" : "FAIL");
}

/* The same block by the accelerator and by the CPU. */
static int turned_wrong(const uint16_t *src, uint16_t side, const uint16_t *out, uint16_t row, uint16_t bw, uint16_t bh,
                        unsigned turn)
{
    int wrong = 0;
    for (uint16_t y = 0; y < bh; y++) {
        for (uint16_t x = 0; x < bw; x++) {
            uint16_t ox = turn == 0 ? x : turn == 1 ? y : turn == 2 ? bw - 1 - x : bh - 1 - y;
            uint16_t oy = turn == 0 ? y : turn == 1 ? bw - 1 - x : turn == 2 ? bh - 1 - y : x;
            wrong += out[(size_t)oy * row + ox] != src[(size_t)y * side + x];
        }
    }
    return wrong;
}

static void turns(uint16_t row)
{
    static const uint16_t blocks[][2] = { { 256, 256 }, { 200, 100 }, { 65, 17 }, { 33, 1 }, { 1, 200 }, { 16, 16 } };
    enum { SIDE = 256 };
    size_t bytes = 0;
    uint16_t *out = duneos_hal_dsi_scanout(&bytes);
    uint16_t *src = osal_mem_aligned_alloc(ALIGN, SIDE * SIDE * 2u, OSAL_MEM_EXTERNAL);
    if (!src || !duneos_hal_dsi_has_rotator()) {
        klog_i(TAG, "turns: nothing to turn with FAIL");
        osal_mem_free(src);
        return;
    }
    for (uint32_t i = 0; i < SIDE * SIDE; i++)
        src[i] = (uint16_t)(i * 40503u >> 3);
    int wrong = 0, bad = 0;
    uint32_t us = 0;
    for (int pass = 0; pass < ROTATIONS; pass++) {
        for (unsigned b = 0; b < sizeof(blocks) / sizeof(blocks[0]); b++) {
            unsigned turn = (unsigned)pass & 3u;
            uint64_t t0 = duneos_hal_monotonic_us();
            int rc = duneos_hal_dsi_rotate(src, SIDE, SIDE, 0, 0, blocks[b][0], blocks[b][1], 0, 0, turn * 90u);
            if (b == 0) us += (uint32_t)(duneos_hal_monotonic_us() - t0);
            (void)esp_cache_msync(out, bytes, ESP_CACHE_MSYNC_FLAG_DIR_M2C);
            int off = rc ? 0 : turned_wrong(src, SIDE, out, row, blocks[b][0], blocks[b][1], turn);
            if (rc || off)
                klog_i(TAG, "turn %u of %ux%u: rc %d, %d pixels wrong FAIL", turn, blocks[b][0], blocks[b][1], rc, off);
            wrong += off;
            bad += rc != 0;
        }
    }
    klog_i(TAG, "turns: %d of 6 sizes, %u us for 256x256, %d pixels wrong, %d refused %s", ROTATIONS,
           (unsigned)(us / ROTATIONS), wrong, bad, !wrong && !bad ? "ok" : "FAIL");
    osal_mem_free(src);
}

static void dsi_probe_task(void *arg)
{
    (void)arg;
    osal_delay_ms(START_MS);
    size_t bytes = 0;
    if (!duneos_hal_dsi_scanout(&bytes)) {
        klog_i(TAG, "no display FAIL");
        osal_task_delete(NULL);
    }
    const uint16_t w = DUNEOS_DISPLAY_NATIVE_COLS, h = DUNEOS_DISPLAY_NATIVE_ROWS;
    registers("host", &MIPI_DSI_HOST, sizeof(MIPI_DSI_HOST) / 4u);
    registers("bridge", &MIPI_DSI_BRIDGE, sizeof(MIPI_DSI_BRIDGE) / 4u);
    uint32_t hz = hertz_x100(1000);
    klog_i(TAG, "scan-out %u.%02u Hz", (unsigned)(hz / 100u), (unsigned)(hz % 100u));
    errors("at rest", 1000);
    panel("at the start");
    flips(w, h);
    size_t before = mem().total_free;
    turns(w);
    klog_i(TAG, "%d B of internal RAM for the accelerator", (int)(before - mem().total_free));
    /* While the script writes to the flash. */
    for (int i = 0; i < LATER; i++) {
        hz = hertz_x100(LATER_MS);
        klog_i(TAG, "later %d: %u.%02u Hz", i + 1, (unsigned)(hz / 100u), (unsigned)(hz % 100u));
    }
    errors("at the end", 1000);
    panel("at the end");
    osal_task_delete(NULL);
}

static void dsi_probe_run(void)
{
    const osal_task_config_t cfg = {
        .name = "dsi_probe", .func = dsi_probe_task, .stack_size = STACK, .priority = 3, .core_id = OSAL_CORE_ANY,
    };
    (void)osal_task_create(&cfg, NULL);
}

DUNEOS_DRIVER_REGISTER(9, dsi_probe_run);
