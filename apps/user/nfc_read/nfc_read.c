/*
 * nfc_read — read-only ISO14443A tag reader on a PN532.
 *
 * Shows the controller's firmware version, then polls InListPassiveTarget
 * (106 kbps type A, one target) and displays UID, ATQA, SAK and a SAK-based
 * card-type guess. Readiness comes from the I2C status byte only: no IRQ
 * line, no block read, nothing ever written to a tag. BACK exits from every
 * screen; an outstanding InListPassiveTarget is aborted with the ACK frame
 * first, so the next launch does not read a stale response.
 */

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>

#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/pn532.h"

extern void duneos_exit(int code);
extern int usleep(unsigned int useconds);

#ifndef DUNEOS_NFC_I2C_DEV
#error "nfc_read needs the nfc capability on a board with a PN532"
#endif

#ifdef DUNEOS_NFC_RESET_PIN
#define NFC_RESET_PIN DUNEOS_NFC_RESET_PIN
#else
#define NFC_RESET_PIN (-1)
#endif

/* Longest wait between two input checks (AC9: <= 200 ms). */
#define POLL_SLICE_MS 100u
/* Pause between two InListPassiveTarget runs, so a tag held still does not
 * keep the I2C bus it shares with the battery gauge busy. */
#define REREAD_PAUSE_US 50000u

#define TEXT_H 12
#define LINE_X 4

#define C_BG    GFX_BLACK
#define C_TEXT  GFX_RGB(220, 220, 220)
#define C_HEAD  GFX_RGB( 90, 200, 240)
#define C_OK    GFX_RGB( 40, 200,  90)
#define C_ERR   GFX_RGB(240,  90,  90)
#define C_DIM   GFX_RGB(140, 140, 140)

static const char ST_WAIT[]  = "waiting for tag";
static const char ST_READ[]  = "tag read";
static const char ST_RETRY[] = "no answer, retrying";
static const char ST_BAD[]   = "bad response";

enum { ROW_HEAD = 0, ROW_UID = 2, ROW_ATQA, ROW_SAK, ROW_TYPE };

typedef struct {
    gfx_ctx_t      *g;
    int             w, h;
    duneos_input_t *in;
    const char     *status;
    int             dirty;
} ui_t;

/* Stream draws land in the kernel framebuffer on a fb0 board and reach the
 * panel only at a flush: one per finished update, never per primitive. */
static void present(ui_t *u)
{
    if (!u->dirty) return;
    u->dirty = 0;
    gfx_flush(u->g);
}

static void line_at(ui_t *u, int y, const char *msg, uint16_t fg)
{
    u->dirty = 1;
    gfx_rect(u->g, 0, y, u->w, TEXT_H, C_BG);
    gfx_text(u->g, LINE_X, y + 2, msg, fg, C_BG);
}

static void row(ui_t *u, int r, const char *msg, uint16_t fg)
{
    line_at(u, r * TEXT_H, msg, fg);
}

static void set_status(ui_t *u, const char *msg, uint16_t fg)
{
    if (u->status == msg) return;
    u->status = msg;
    line_at(u, u->h - 2 * TEXT_H, msg, fg);
}

static void draw_hint(ui_t *u)
{
    char line[48];
    snprintf(line, sizeof(line), "%s exits",
             duneos_input_intent_label(&u->in->topo, INPUT_INTENT_BACK));
    line_at(u, u->h - TEXT_H, line, C_DIM);
}

static void draw_target(ui_t *u, const pn532_target_t *t)
{
    char line[64];
    int k = snprintf(line, sizeof(line), "UID  ");
    for (int i = 0; i < t->uid_len && k < (int)sizeof(line) - 3; i++)
        k += snprintf(line + k, sizeof(line) - (size_t)k, i ? ":%02X" : "%02X", t->uid[i]);
    row(u, ROW_UID, line, C_OK);
    snprintf(line, sizeof(line), "ATQA 0x%04X", t->atqa);
    row(u, ROW_ATQA, line, C_TEXT);
    snprintf(line, sizeof(line), "SAK  0x%02X", t->sak);
    row(u, ROW_SAK, line, C_TEXT);
    snprintf(line, sizeof(line), "Type %s", pn532_card_type(t->sak));
    row(u, ROW_TYPE, line, C_TEXT);
}

/* Drains whatever input is pending without blocking. Returns 1 on BACK. */
static int back_pending(ui_t *u)
{
    int ifd = duneos_input_fd(u->in);
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        struct timeval tv = { 0, 0 };
        if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(u->in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return 0;
        for (int i = 0; i < n; i++)
            if (it[i].kind == INPUT_INTENT_BACK) return 1;
    }
}

static void wait_back(ui_t *u)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(u->in, it, INPUT_INTENT_BATCH_MAX);
        if (n < 0) return;
        for (int i = 0; i < n; i++)
            if (it[i].kind == INPUT_INTENT_BACK) return;
    }
}

/* The first screen. Returns 0 when a PN532 answered with IC 0x32. */
static int chip_up(ui_t *u, pn532_t *nfc)
{
    char line[64];
    const pn532_cfg_t cfg = {
        .i2c_dev   = DUNEOS_NFC_I2C_DEV,
        .addr      = DUNEOS_NFC_ADDR,
        .reset_pin = NFC_RESET_PIN,
    };
    int rc = pn532_open(nfc, &cfg);
    if (rc < 0) {
        snprintf(line, sizeof(line), "open %s: %d", DUNEOS_NFC_I2C_DEV, rc);
        row(u, ROW_HEAD, line, C_ERR);
        return rc;
    }
    pn532_fw_t fw;
    if ((rc = pn532_wake(nfc)) < 0 || (rc = pn532_get_firmware(nfc, &fw)) < 0) {
        snprintf(line, sizeof(line), "PN532 no answer (%d)", rc);
        row(u, ROW_HEAD, line, C_ERR);
        return rc;
    }
    if (fw.ic != PN532_IC_PN532) {
        snprintf(line, sizeof(line), "PN532 IC 0x%02X, not 0x%02X",
                 fw.ic, PN532_IC_PN532);
        row(u, ROW_HEAD, line, C_ERR);
        return -ENODEV;
    }
    snprintf(line, sizeof(line), "PN532 v%u.%u", fw.ver, fw.rev);
    row(u, ROW_HEAD, line, C_HEAD);
    return 0;
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    ui_t u = { .g = g, .in = &in };
    uint16_t w, h;
    gfx_get_info(g, &w, &h);
    u.w = w;
    u.h = h;
    gfx_fill(g, C_BG);
    draw_hint(&u);

    pn532_t nfc;
    int up = chip_up(&u, &nfc);
    present(&u);
    if (up != 0) {
        wait_back(&u);
        pn532_close(&nfc);
        duneos_input_close(&in);
        gfx_close(g);
        duneos_exit(12);
    }

    set_status(&u, ST_WAIT, C_DIM);
    present(&u);
    pn532_target_t last = { 0 };
    int outstanding = 0;
    int maybe_pending = 0;
    int quit = 0;
    while (!quit) {
        if (!outstanding) {
            int rc = pn532_list_start(&nfc);
            if (rc < 0) {
                /* The frame may have reached the chip even though its ACK did not
                 * come back: abort before retrying or leaving, so no stale
                 * response is left for the next command or the next launch. */
                maybe_pending = 1;
                pn532_abort(&nfc);
                set_status(&u, ST_RETRY, C_ERR);
                present(&u);
                usleep(POLL_SLICE_MS * 1000u);
                quit = back_pending(&u);
                continue;
            }
            outstanding = 1;
            maybe_pending = 0;
        }

        pn532_target_t t;
        int rc = pn532_list_poll(&nfc, &t, POLL_SLICE_MS);
        if (rc == -ETIMEDOUT) {
            set_status(&u, ST_WAIT, C_DIM);
        } else {
            outstanding = 0;
            if (rc == 1) {
                if (t.uid_len != last.uid_len ||
                    memcmp(t.uid, last.uid, t.uid_len) != 0) {
                    draw_target(&u, &t);
                    last = t;
                }
                set_status(&u, ST_READ, C_OK);
            } else if (rc == 0) {
                set_status(&u, ST_WAIT, C_DIM);
            } else {
                set_status(&u, ST_BAD, C_ERR);
            }
        }

        present(&u);
        quit = back_pending(&u);
        if (!quit && !outstanding) usleep(REREAD_PAUSE_US);
    }

    if (outstanding || maybe_pending) pn532_abort(&nfc);
    pn532_close(&nfc);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
