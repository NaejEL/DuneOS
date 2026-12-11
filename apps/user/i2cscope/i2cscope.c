/*
 * i2cscope — I2C Swiss-army knife (contest 2026 forensic centrepiece).
 *
 * Multi-screen app, one file per tool (reference layout for DuneOS apps):
 *   scan.c  — probe the bus, list ACKing addresses, drill in to hexdump regs.
 *   xfer.c  — write arbitrary bytes to an address and read the response back,
 *             in one combined transaction; the primitive SMBus composes from.
 *   sniff.c — passively capture SCL/SDA via /dev/logic0, decode I2C on-device,
 *             and save the raw capture as a PulseView-openable VCD on /sd.
 *
 * This file owns app_main, the top-level menu, the shared hardware/UI context
 * (the g_* globals declared in i2cscope.h), and the event dispatch. Each screen
 * module exposes <s>_open()/<s>_event(); dbt compiles every *.c in the app dir
 * automatically. Bus access is the Linux-style /dev/i2c-0 interface (i2c_msg +
 * I2C_RDWR) plus the SDK libsmbus for register reads.
 */

#include "i2cscope.h"

extern void duneos_exit(int code);

#define DEFAULT_SCL_PIN 1        /* fallback if board.info has no i2c pins */
#define DEFAULT_SDA_PIN 2

/* Shared context (declared extern in i2cscope.h). */
gfx_ctx_t *g_gfx;
ui_t      *g_ui;
duneos_input_t g_in;
int        g_i2c   = -1;
uint16_t   g_sw, g_sh;
int        g_bar_h;
int        g_scl_pin = DEFAULT_SCL_PIN;
int        g_sda_pin = DEFAULT_SDA_PIN;

enum { SCR_MENU, SCR_SCAN, SCR_XFER, SCR_SNIFF, SCR_SCENARIO };
static int s_scr;

static ui_list_t s_menu;
static const char *const k_menu[] = { "Scan bus", "Xfer bus", "Sniff bus", "Scenarios" };
#define N_MENU 4

/* Read an integer "<key>: <n>" value from /board.info, or `def`. Keeps
 * the app board-agnostic — the same .dap reads each board's pins at runtime. */
static int board_info_int(const char *key, int def)
{
    int fd = open("/board.info", O_RDONLY);
    if (fd < 0) return def;
    char buf[768];
    int n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return def;
    buf[n] = '\0';

    char pat[24];
    snprintf(pat, sizeof(pat), "%s:", key);
    char *p = strstr(buf, pat);
    if (!p) return def;
    p += strlen(pat);
    while (*p == ' ') p++;
    int neg = (*p == '-'); if (neg) p++;
    if (*p < '0' || *p > '9') return def;
    int v = 0;
    while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0');
    return neg ? -v : v;
}

/* ----- input helpers shared by the screens ------------------------------ */

#define ENTRY_LINE_H 12   /* ui_text_entry's line, above the vkbd grid */
#define VKBD_ROW_H   10

static ui_action_menu_t s_act;

bool scope_has_keyboard(void)
{
    return duneos_input_has_keyboard(&g_in.topo);
}

const char *scope_ctl(uint8_t intent)
{
    const char *s = duneos_input_intent_label(&g_in.topo, intent);
    return s ? s : "?";
}

const char *scope_letter_hint(char *buf, int cap, char letter, const char *verb)
{
    const char *menu = duneos_input_intent_label(&g_in.topo, INPUT_INTENT_MENU);
    if (scope_has_keyboard())
        snprintf(buf, (size_t)cap, "%c=%s  ", letter, verb);
    else if (menu)
        snprintf(buf, (size_t)cap, "%s=menu  ", menu);
    else
        buf[0] = '\0';
    return buf;
}

bool scope_is_letter(const duneos_intent_t *it, char lower)
{
    return it->kind == INPUT_INTENT_TEXT &&
           (it->ch == lower || it->ch == (char)(lower - 'a' + 'A'));
}

/* On a keyboard the ALT pair is Left/Right, which these lists never took; on a
 * wheel it is the latched wheel, which must keep moving them. */
ui_list_event_t scope_list_intent(ui_list_t *l, const duneos_intent_t *it)
{
    if (scope_has_keyboard() &&
        (it->kind == INPUT_INTENT_ALT_PREV || it->kind == INPUT_INTENT_ALT_NEXT))
        return UI_LIST_NONE;
    return ui_list_intent(l, it);
}

int scope_entry_init(ui_text_entry_t *te, char *buf, int cap, const char *prompt)
{
    bool kb = scope_has_keyboard();
    int h = kb ? ENTRY_LINE_H : ENTRY_LINE_H + ui_vkbd_rows() * VKBD_ROW_H;
    int y = kb ? g_sh - 10 : g_sh - h;
    ui_text_entry_init(te, 2, y, g_sw - 2, h, buf, NULL, cap, prompt,
                       false, kb, ui_vkbd_backend());
    return y - 2;
}

/* ui_input_clear empties the shared buffer but not the vkbd's own length, and
 * the vkbd would append the next command after the stale one. */
void scope_entry_clear(ui_text_entry_t *te)
{
    ui_input_clear(&te->line);
    te->vkbd.len = 0;
}

/* Up/Down on a keyboard did nothing in these prompts; ui_input_intent would
 * make them move the cursor (Q2 of SPEC-input-03b). */
ui_text_entry_event_t scope_entry_intent(ui_text_entry_t *te, const duneos_intent_t *it)
{
    if (!te->use_vkbd &&
        (it->kind == INPUT_INTENT_PREV || it->kind == INPUT_INTENT_NEXT))
        return UI_TEXT_ENTRY_NONE;
    return ui_text_entry_intent(te, it);
}

static void act_draw(void)
{
    ui_action_menu_draw(g_ui, &s_act);
    char hint[40];
    snprintf(hint, sizeof(hint), "%s=run  %s=close",
             scope_ctl(INPUT_INTENT_VALIDATE), scope_ctl(INPUT_INTENT_BACK));
    ui_statusbar(g_ui, hint);
    ui_flush(g_ui);
}

void scope_act_open(const ui_action_t *acts, int n)
{
    int h = (n + 1) * UI_ACTION_MENU_ROW_H + 2 * ui_theme(g_ui)->pad;
    int w = g_sw / 2;
    ui_action_menu_init(&s_act, (g_sw - w) / 2, (g_sh - h) / 2, w, h,
                        "Actions", acts, n);
    act_draw();
}

int scope_act_intent(const duneos_intent_t *it)
{
    int r = ui_action_menu_intent(&s_act, it);
    if (r == UI_ACTION_MENU_MOVED) act_draw();
    return r;
}

/* ----- top-level menu ----------------------------------------------------- */

static void menu_draw(void)
{
    ui_clear(g_ui);
    ui_titlebar(g_ui, "i2cscope");
    ui_list_draw(g_ui, &s_menu);
    char hint[40];
    snprintf(hint, sizeof(hint), "%s=open  %s=quit",
             scope_ctl(INPUT_INTENT_VALIDATE), scope_ctl(INPUT_INTENT_BACK));
    ui_statusbar(g_ui, hint);
    ui_flush(g_ui);
}

/* Returns 1 to quit the app. */
static int dispatch(const duneos_intent_t *it)
{
    if (s_scr == SCR_MENU) {
        switch (scope_list_intent(&s_menu, it)) {
        case UI_LIST_MOVED: ui_list_draw(g_ui, &s_menu); ui_flush(g_ui); break;
        case UI_LIST_SELECT:
            switch (s_menu.sel) {
            case 0: s_scr = SCR_SCAN;     scan_open();     break;
            case 1: s_scr = SCR_XFER;     xfer_open();     break;
            case 2: s_scr = SCR_SNIFF;    sniff_open();    break;
            case 3: s_scr = SCR_SCENARIO; scenario_open(); break;
            }
            break;
        case UI_LIST_CANCEL: return 1;
        case UI_LIST_NONE: break;
        }
        return 0;
    }

    int pop = 0;
    switch (s_scr) {
    case SCR_SCAN:     pop = scan_event(it);     break;
    case SCR_XFER:     pop = xfer_event(it);     break;
    case SCR_SNIFF:    pop = sniff_event(it);    break;
    case SCR_SCENARIO: pop = scenario_event(it); break;
    }
    if (pop) { s_scr = SCR_MENU; menu_draw(); }
    return 0;
}

void app_main(void)
{
    g_gfx = gfx_open_mode(GFX_MODE_STREAM);
    if (!g_gfx) duneos_exit(10);
    if (duneos_input_open(&g_in) != 0) { gfx_close(g_gfx); duneos_exit(11); }
    g_ui = ui_create(g_gfx);
    if (!g_ui) { duneos_input_close(&g_in); gfx_close(g_gfx); duneos_exit(10); }

    g_i2c = open("/dev/i2c-0", O_RDWR);
    if (g_i2c < 0) {
        /* Board without an I2C bus — e.g. CardPuter with the Grove port
         * reassigned to the radar UART (boards/m5stack-cardputer/board.yaml,
         * PO decision Q1). Report cleanly instead of dying with a bare code. */
        ui_message(g_ui, "i2cscope",
                   "no /dev/i2c-0 on this board\n"
                   "Grove port is radar UART\n"
                   "any input quits");
        ui_flush(g_ui);
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        while (duneos_input_read(&g_in, it, INPUT_INTENT_BATCH_MAX) == 0)
            ;
        ui_destroy(g_ui);
        duneos_input_close(&g_in);
        gfx_close(g_gfx);
        duneos_exit(12);
    }

    ui_size(g_ui, &g_sw, &g_sh);
    g_bar_h = 8 + 2 * ui_theme(g_ui)->pad;

    g_scl_pin = board_info_int("i2c0_scl", DEFAULT_SCL_PIN);
    g_sda_pin = board_info_int("i2c0_sda", DEFAULT_SDA_PIN);

    ui_list_init(&s_menu, 0, g_bar_h, g_sw, g_sh - 2 * g_bar_h);
    ui_list_set_items(&s_menu, k_menu, N_MENU);

    s_scr = SCR_MENU;
    menu_draw();

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = duneos_input_read(&g_in, it, INPUT_INTENT_BATCH_MAX);
        for (int i = 0; i < n; i++)
            if (dispatch(&it[i])) goto done;
    }

done:
    ui_destroy(g_ui);
    close(g_i2c);
    duneos_input_close(&g_in);
    gfx_close(g_gfx);
    duneos_exit(0);
}
