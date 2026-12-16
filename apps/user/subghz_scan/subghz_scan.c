/*
 * subghz_scan — receive-only RSSI sweep of the 433 MHz ISM band on a CC1101.
 *
 * Register polling only: each point is IDLE → retune → RX → read RSSI. No GDO
 * interrupt, no capture, nothing ever transmitted. One bar per point, the
 * number of points set by the panel width. PREV/NEXT move a cursor that reads
 * out frequency and dBm; BACK exits.
 */

#include <stdio.h>
#include <stdint.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/board.h"
#include "duneos/cc1101.h"
#include "duneos/gfx.h"
#include "duneos/input.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_RADIO_SPI_DEV
#error "subghz_scan needs the radio capability on a board with a raw-SPI radio"
#endif

#define BAND_LO_HZ  433050000u
#define BAND_HI_HZ  434790000u

#define BAR_W       4
#define N_BARS      (DUNEOS_DISPLAY_WIDTH / BAR_W)
#define TEXT_H      10

#define DBM_FLOOR   (-120)
#define DBM_CEIL    (-20)

#define C_BG     GFX_BLACK
#define C_BAR    GFX_RGB( 40, 200,  90)
#define C_CURSOR GFX_RGB(255, 210,   0)
#define C_TEXT   GFX_RGB(220, 220, 220)
#define C_ERR    GFX_RGB(240,  90,  90)

typedef struct {
    gfx_ctx_t *g;
    int        w, h;
    int        plot_top, plot_h;
    int16_t    dbm[N_BARS];
    int        cursor;
    int        max_i;
} scan_t;

static uint32_t bar_hz(int i)
{
    return BAND_LO_HZ + (uint32_t)(((uint64_t)(BAND_HI_HZ - BAND_LO_HZ) * (uint32_t)i)
                                   / (N_BARS - 1));
}

static void text_line(scan_t *s, int y, const char *msg, uint16_t fg)
{
    gfx_rect(s->g, 0, y, s->w, TEXT_H, C_BG);
    gfx_text(s->g, 2, y + 1, msg, fg, C_BG);
}

static void draw_bar(scan_t *s, int i)
{
    int dbm = s->dbm[i];
    if (dbm < DBM_FLOOR) dbm = DBM_FLOOR;
    if (dbm > DBM_CEIL)  dbm = DBM_CEIL;
    int bh = (dbm - DBM_FLOOR) * s->plot_h / (DBM_CEIL - DBM_FLOOR);
    int x  = i * BAR_W;
    uint16_t fg = (i == s->cursor) ? C_CURSOR : C_BAR;
    gfx_rect(s->g, x, s->plot_top, BAR_W - 1, s->plot_h - bh, C_BG);
    gfx_rect(s->g, x, s->plot_top + s->plot_h - bh, BAR_W - 1, bh, fg);
}

static void draw_readout(scan_t *s)
{
    char line[48];
    uint32_t c = bar_hz(s->cursor), m = bar_hz(s->max_i);
    snprintf(line, sizeof(line), "%3lu.%03lu %4d dBm  max %3lu.%03lu %4d",
             (unsigned long)(c / 1000000u), (unsigned long)(c % 1000000u / 1000u),
             s->dbm[s->cursor],
             (unsigned long)(m / 1000000u), (unsigned long)(m % 1000000u / 1000u),
             s->dbm[s->max_i]);
    text_line(s, s->h - TEXT_H, line, C_TEXT);
}

static void move_cursor(scan_t *s, int delta)
{
    int old = s->cursor;
    s->cursor = (s->cursor + delta + N_BARS) % N_BARS;
    draw_bar(s, old);
    draw_bar(s, s->cursor);
    draw_readout(s);
}

/* Drains whatever input is pending without blocking the sweep. Returns 1 when
 * the user asked to leave. */
static int poll_input(scan_t *s, duneos_input_t *in)
{
    int ifd = duneos_input_fd(in);
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, 0 };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return 0;
        int moved = 0;
        for (int i = 0; i < n; i++) {
            switch (it[i].kind) {
            case INPUT_INTENT_BACK:     return 1;
            case INPUT_INTENT_PREV:
            case INPUT_INTENT_ALT_PREV: move_cursor(s, -1); moved = 1; break;
            case INPUT_INTENT_NEXT:
            case INPUT_INTENT_ALT_NEXT: move_cursor(s, +1); moved = 1; break;
            default: break;
            }
        }
        if (moved) gfx_flush(s->g);
    }
}

static void wait_back(duneos_input_t *in)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return;
        for (int i = 0; i < n; i++)
            if (it[i].kind == INPUT_INTENT_BACK) return;
    }
}

static int radio_up(cc1101_t *radio, scan_t *s)
{
    const cc1101_cfg_t cfg = {
        .spi_dev = DUNEOS_RADIO_SPI_DEV,
        .cs_pin  = DUNEOS_RADIO_CS_PIN,
        .xosc_hz = DUNEOS_RADIO_XOSC_HZ,
#ifdef DUNEOS_RADIO_RFSW_433_SW1
        .sw1_pin = DUNEOS_RADIO_SW1_PIN,
        .sw2_pin = DUNEOS_RADIO_SW2_PIN,
#else
        .sw1_pin = -1,
        .sw2_pin = -1,
#endif
    };
    char line[48];
    int rc = cc1101_open(radio, &cfg);
    if (rc < 0) {
        snprintf(line, sizeof(line), "open %s: %d", DUNEOS_RADIO_SPI_DEV, rc);
        text_line(s, 0, line, C_ERR);
        return rc;
    }
#ifdef DUNEOS_RADIO_RFSW_433_SW1
    rc = cc1101_rf_switch(radio, DUNEOS_RADIO_RFSW_433_SW1, DUNEOS_RADIO_RFSW_433_SW2);
    if (rc < 0) {
        snprintf(line, sizeof(line), "rf switch: %d", rc);
        text_line(s, 0, line, C_ERR);
        return rc;
    }
#endif
    uint8_t pn = 0, ver = 0;
    if ((rc = cc1101_reset(radio)) < 0 ||
        (rc = cc1101_read_ids(radio, &pn, &ver)) < 0 ||
        (rc = cc1101_config_rssi_scan(radio)) < 0) {
        snprintf(line, sizeof(line), "cc1101 init: %d", rc);
        text_line(s, 0, line, C_ERR);
        return rc;
    }
    /* VERSION 0x14 is the data-sheet value; clones report others. Shown,
     * never refused. */
    snprintf(line, sizeof(line), "subghz_scan  CC1101 part %02X ver %02X%s",
             pn, ver, ver == 0x14 ? "" : " ?");
    text_line(s, 0, line, ver == 0x14 ? C_TEXT : C_ERR);
    return 0;
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    scan_t s = { .g = g };
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    s.w        = w;
    s.h        = h;
    s.plot_top = TEXT_H + 2;
    s.plot_h   = s.h - 2 * TEXT_H - 4;
    s.cursor   = N_BARS / 2;
    for (int i = 0; i < N_BARS; i++) s.dbm[i] = DBM_FLOOR;
    gfx_fill(g, C_BG);

    cc1101_t radio;
    int up = radio_up(&radio, &s);
    if (up != 0) {
        text_line(&s, s.h - TEXT_H, "BACK exits", C_TEXT);
        gfx_flush(g);
        wait_back(&in);
        cc1101_close(&radio);
        duneos_input_close(&in);
        gfx_close(g);
        duneos_exit(12);
    }

    gfx_flush(g);

    int quit = 0;
    while (!quit) {
        int max_i = 0;
        for (int i = 0; i < N_BARS && !quit; i++) {
            int dbm;
            int rc = cc1101_measure(&radio, bar_hz(i), &dbm);
            if (rc < 0) {
                char line[32];
                snprintf(line, sizeof(line), "measure: %d", rc);
                text_line(&s, s.h - TEXT_H, line, C_ERR);
                dbm = DBM_FLOOR;
            }
            s.dbm[i] = (int16_t)dbm;
            if (s.dbm[i] > s.dbm[max_i]) max_i = i;
            draw_bar(&s, i);
            quit = poll_input(&s, &in);
        }
        s.max_i = max_i;
        if (!quit) draw_readout(&s);
        gfx_flush(g);
    }

    cc1101_strobe(&radio, CC1101_SIDLE);
    cc1101_close(&radio);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
