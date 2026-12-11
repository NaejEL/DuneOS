#pragma once

/*
 * i2cscope — shared app context for the screen modules.
 *
 * The app is split into one file per tool to serve as the reference layout for
 * a multi-screen DuneOS app: i2cscope.c owns app_main + the menu + the event
 * dispatch; scan.c / xfer.c / sniff.c each own one screen. dbt compiles every
 * *.c in the app dir automatically, and -I<app_dir> makes this header visible
 * as "i2cscope.h" — so adding a screen is: drop a new .c, expose open()/event().
 *
 * Each screen exposes:
 *   void <s>_open(void)  — enter the screen: (re)init widgets, draw.
 *   int  <s>_event(it)   — handle one intent; return 1 to pop back to the
 *                          menu, 0 to stay. Screens own their sub-state.
 *
 * Input is intents only (<duneos/input.h>, INPUT-03b), so the same .dap runs
 * on a keyboard and on a wheel. A letter command a keyboard types is reached
 * on a board without one through INPUT_INTENT_MENU and the action menu.
 */

#include <unistd.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>

#include "duneos/i2c_ioctl.h"
#include "duneos/input.h"
#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/ui_text_entry.h"
#include "duneos/ui_action_menu.h"

/* Shared hardware + UI context, defined in i2cscope.c. */
extern gfx_ctx_t *g_gfx;
extern ui_t      *g_ui;
extern duneos_input_t g_in;
extern int        g_i2c;       /* /dev/i2c-0        */
extern uint16_t   g_sw, g_sh;  /* screen size       */
extern int        g_bar_h;     /* title/status bar height */
extern int        g_scl_pin, g_sda_pin;  /* resolved from board.info */

/* Colour palette shared by the colour-coded screens. */
#define C_MARK GFX_RGB(  0, 200, 200)   /* START / STOP        */
#define C_ADDR GFX_RGB( 90, 170, 255)   /* address + R/W       */
#define C_DATA GFX_RGB(225, 225, 225)   /* data / written byte */
#define C_ACK  GFX_RGB( 70, 220, 110)   /* ACK                 */
#define C_NACK GFX_RGB(240,  90,  90)   /* NACK                */
#define C_RESP GFX_RGB(255, 200,  90)   /* xfer read-back      */

static inline int hexnib(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

/* Input helpers shared by the screens, defined in i2cscope.c. */
bool        scope_has_keyboard(void);
/* The board's word for the control producing `intent`, or "?" if it has none. */
const char *scope_ctl(uint8_t intent);
/* "R=scan  " on a keyboard, "Hold=menu  " where MENU exists, "" otherwise. */
const char *scope_letter_hint(char *buf, int cap, char letter, const char *verb);
bool        scope_is_letter(const duneos_intent_t *it, char lower);
ui_list_event_t scope_list_intent(ui_list_t *l, const duneos_intent_t *it);

/* Prompt line (keyboard) or prompt + on-screen keyboard (no keyboard), at the
 * bottom of the screen. Returns the y the result area above it must end at. */
int  scope_entry_init(ui_text_entry_t *te, char *buf, int cap, const char *prompt);
void scope_entry_clear(ui_text_entry_t *te);
ui_text_entry_event_t scope_entry_intent(ui_text_entry_t *te, const duneos_intent_t *it);

/* One shared action menu. scope_act_intent redraws on a move and returns the
 * ui_action_menu_intent result; any result but NONE/MOVED closes it. */
void scope_act_open(const ui_action_t *acts, int n);
int  scope_act_intent(const duneos_intent_t *it);

/* Screen modules. */
void scan_open(void);      int scan_event(const duneos_intent_t *it);
void xfer_open(void);      int xfer_event(const duneos_intent_t *it);
void sniff_open(void);     int sniff_event(const duneos_intent_t *it);
void scenario_open(void);  int scenario_event(const duneos_intent_t *it);
