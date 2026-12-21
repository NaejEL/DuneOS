#pragma once

/*
 * The interface, in the colours of the system theme: a main screen made of the gauge
 * widgets that repaints only the fields that changed (a rectangle at a time, at most
 * 5 Hz, the state in plain words from bala_screen), the action menu and the two confirmation screens. Device glue; the intent
 * map it follows is bala_keys.
 */

#include <stdbool.h>

#include "bala_run.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_gauge.h"

typedef enum {
    BALA_M_ENABLE = 0,        /* the label says Enable or Disable */
    BALA_M_TRIM_UP,
    BALA_M_TRIM_DOWN,
    BALA_M_LEARN,
    BALA_M_SAVE,
    BALA_M_TRICK_R90,
    BALA_M_TRICK_L90,
    BALA_M_TRICK_R180,
    BALA_M_TRICK_L180,
    BALA_M_TRICK_SPIN,
    BALA_M_TRICK_STEP_F,
    BALA_M_TRICK_STEP_B,
    BALA_M_WHEEL,
    BALA_M_REMOTE,            /* the label says Remote: on or Remote: off */
    BALA_M_EXIT,
    BALA_M_COUNT
} bala_menu_id_t;

#define BALA_UI_FIELDS    12
#define BALA_UI_FIELD_LEN 48

typedef struct {
    gfx_ctx_t *gfx;
    ui_t      *ui;
    uint16_t   w, h;
    int        bar_h;
    char       shown[BALA_UI_FIELDS][BALA_UI_FIELD_LEN];
    int        shown_tilt, shown_out_l, shown_out_r;
    ui_action_menu_t menu;
    ui_action_t      items[BALA_M_COUNT];
    char       enable_label[24], learn_label[24], remote_label[24];
    const char *remote_text;
    bool       remote_on;
    bool       no_sd;            /* the recording was skipped for want of a card */
    const char *status;
    uint32_t   last_ms;
} bala_ui_t;

int  bala_ui_open(bala_ui_t *u);
void bala_ui_close(bala_ui_t *u);

/* Repaints the whole main screen, or only the fields that changed since the last paint
 * when `force` is false; at most 5 Hz, otherwise nothing is drawn. */
void bala_ui_main(bala_ui_t *u, const bala_run_snap_t *s, uint32_t now_ms, bool force);

void bala_ui_menu_open(bala_ui_t *u, const bala_run_snap_t *s);
void bala_ui_menu_draw(bala_ui_t *u);

typedef enum { BALA_CONFIRM_ENABLE, BALA_CONFIRM_WHEEL } bala_confirm_t;
void bala_ui_confirm(bala_ui_t *u, bala_confirm_t which);

/* The remote's row on the main screen (a state, an error, or the URL with its token) and
 * whether the menu offers to turn it off. Repainted with the next bala_ui_main. `text` is
 * kept by pointer, not copied: it must outlive the screen. */
void bala_ui_remote(bala_ui_t *u, const char *text, bool on);

/* A one-line result on the main screen's last row, e.g. "saved" or a trick refusal. */
void bala_ui_status(bala_ui_t *u, const char *text);

/* The text for a refused trick, or NULL for OK. */
const char *bala_ui_trick_reason(bala_trick_reason_t r);
