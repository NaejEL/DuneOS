/*
 * subghz_replay — browse Flipper ".sub" captures on the SD card and replay a
 * RAW one once on the CC1101.
 *
 * Two screens: a file browser over DUNEOS_SUBGHZ_DIR, and a detail view that
 * parses the selection (sdk/radio/sub_file.c), shows its frequency / preset /
 * protocol, and on the transmit intent keys the RAW timing array out once
 * through the OOK/2-FSK async path (sdk/radio/libcc1101.c). BACK leaves the
 * detail view, then the app.
 *
 * This is a general one-shot replay of a signal the operator captured
 * themselves. The frequency it will transmit on is shown before it sends; the
 * CC1101 is an OOK / 2-FSK transceiver, not a LoRa or Meshtastic radio.
 * Region and frequency legality is the operator's responsibility.
 */

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "duneos/board.h"
#include "duneos/cc1101.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/sub_file.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);

#ifndef DUNEOS_RADIO_SPI_DEV
#error "subghz_replay needs the radio capability on a board with a raw-SPI radio"
#endif

#ifndef DUNEOS_SUBGHZ_DIR
#define DUNEOS_SUBGHZ_DIR "/sd/subghz"
#endif

#define MAX_FILES       64
#define NAME_LEN        64
#define PATH_LEN        160
#define SUB_TEXT_MAX    8192
#define SUB_MAX_SAMPLES 1024
#define TX_POWER        0xC0u

static char        s_names[MAX_FILES][NAME_LEN];
static const char *s_name_ptrs[MAX_FILES];
static int         s_count;

static char    s_text[SUB_TEXT_MAX];
static int32_t s_samples[SUB_MAX_SAMPLES];

static int scan_dir(void)
{
    s_count = 0;
    DIR *d = opendir(DUNEOS_SUBGHZ_DIR);
    if (!d) return -1;
    struct dirent *e;
    while (s_count < MAX_FILES && (e = readdir(d)) != NULL) {
        if (!sub_is_sub_filename(e->d_name)) continue;
        snprintf(s_names[s_count], NAME_LEN, "%s", e->d_name);
        s_name_ptrs[s_count] = s_names[s_count];
        s_count++;
    }
    closedir(d);
    return 0;
}

/* Read the whole file into s_text, NUL terminated. Returns 0 and sets *out_len
 * on success, -1 on failure. */
static int read_file(const char *name, int *out_len)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", DUNEOS_SUBGHZ_DIR, name);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int total = 0;
    for (;;) {
        size_t room = (size_t)(SUB_TEXT_MAX - 1 - total);
        if (room == 0) {
            /* Buffer full (SUB_TEXT_MAX-1 content bytes read): one more byte
             * means the file is too large to hold, so reject it. */
            char probe;
            ssize_t more = read(fd, &probe, 1);
            if (more != 0) { close(fd); return -1; }
            break;
        }
        ssize_t got = read(fd, s_text + total, room);
        if (got < 0) { close(fd); return -1; }
        if (got == 0) break;
        total += (int)got;
    }
    close(fd);
    s_text[total] = '\0';
    *out_len = total;
    return 0;
}

/* Antenna-switch levels for the file's band, from whatever the board declares.
 * Returns 0 and fills the sw1/sw2 outputs, or -1 when no table applies. */
static int band_switch(uint32_t hz, int *sw1, int *sw2)
{
    (void)hz; (void)sw1; (void)sw2;
#if defined(DUNEOS_RADIO_RFSW_315_SW1)
    if (hz < 390000000u) { *sw1 = DUNEOS_RADIO_RFSW_315_SW1; *sw2 = DUNEOS_RADIO_RFSW_315_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_433_SW1)
    if (hz < 700000000u) { *sw1 = DUNEOS_RADIO_RFSW_433_SW1; *sw2 = DUNEOS_RADIO_RFSW_433_SW2; return 0; }
#endif
#if defined(DUNEOS_RADIO_RFSW_868_SW1)
    { *sw1 = DUNEOS_RADIO_RFSW_868_SW1; *sw2 = DUNEOS_RADIO_RFSW_868_SW2; return 0; }
#elif defined(DUNEOS_RADIO_RFSW_915_SW1)
    { *sw1 = DUNEOS_RADIO_RFSW_915_SW1; *sw2 = DUNEOS_RADIO_RFSW_915_SW2; return 0; }
#endif
    return -1;
}

/* Replay `n` samples once on `hz` with `preset`'s modulation. Returns 0 or a
 * negative errno; *stage names the step that failed for the status line. */
static int transmit(const sub_meta_t *m, const int32_t *samples, size_t n,
                    const char **stage)
{
    const cc1101_cfg_t cfg = {
        .spi_dev  = DUNEOS_RADIO_SPI_DEV,
        .cs_pin   = DUNEOS_RADIO_CS_PIN,
        .xosc_hz  = DUNEOS_RADIO_XOSC_HZ,
        .gdo0_pin = DUNEOS_RADIO_GDO0_PIN,
#if defined(DUNEOS_RADIO_RFSW_433_SW1) || defined(DUNEOS_RADIO_RFSW_315_SW1) \
    || defined(DUNEOS_RADIO_RFSW_868_SW1) || defined(DUNEOS_RADIO_RFSW_915_SW1)
        .sw1_pin  = DUNEOS_RADIO_SW1_PIN,
        .sw2_pin  = DUNEOS_RADIO_SW2_PIN,
#else
        .sw1_pin  = -1,
        .sw2_pin  = -1,
#endif
    };
    cc1101_t radio;
    int rc;
    *stage = "open";
    if ((rc = cc1101_open(&radio, &cfg)) < 0) return rc;

    int sw1, sw2;
    if (band_switch(m->frequency_hz, &sw1, &sw2) == 0) {
        *stage = "rf switch";
        if ((rc = cc1101_rf_switch(&radio, sw1, sw2)) < 0) goto done;
    }
    *stage = "reset";
    if ((rc = cc1101_reset(&radio)) < 0) goto done;
    *stage = "config";
    if ((rc = cc1101_config_tx(&radio, sub_preset_mod(m->preset), TX_POWER)) < 0) goto done;
    *stage = "freq";
    if ((rc = cc1101_set_freq(&radio, m->frequency_hz)) < 0) goto done;
    *stage = "transmit";
    rc = cc1101_transmit_raw(&radio, samples, n);
done:
    cc1101_strobe(&radio, CC1101_SIDLE);
    cc1101_close(&radio);
    return rc;
}

/* The detail / transmit screen for one file. Returns when BACK is pressed. */
static void detail(ui_t *ui, duneos_input_t *in, const char *name)
{
    ui_clear(ui);
    ui_titlebar(ui, name);

    int len = 0;
    sub_meta_t m;
    size_t n = 0;
    char line[64];

    int parsed = -1;
    if (read_file(name, &len) == 0)
        parsed = sub_parse(s_text, (size_t)len, &m, s_samples, SUB_MAX_SAMPLES, &n);

    if (parsed != 0) {
        snprintf(line, sizeof(line), "unreadable (%d)", parsed);
        ui_label(ui, 4, 24, ui_screen_w(ui) - 8, line, UI_ALIGN_LEFT,
                 ui_theme(ui)->fg, ui_theme(ui)->bg);
        ui_statusbar(ui, "Back");
    } else {
        sub_format_meta(&m, line, sizeof(line));
        ui_label(ui, 4, 24, ui_screen_w(ui) - 8, line, UI_ALIGN_LEFT,
                 ui_theme(ui)->fg, ui_theme(ui)->bg);
        snprintf(line, sizeof(line), "%u samples%s", (unsigned)n,
                 m.replayable ? "" : "  (not replayable)");
        ui_label(ui, 4, 40, ui_screen_w(ui) - 8, line, UI_ALIGN_LEFT,
                 ui_theme(ui)->fg, ui_theme(ui)->bg);
        ui_statusbar(ui, m.replayable ? "OK: transmit once   Back" : "Back");
    }
    ui_flush(ui);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return;
        for (int i = 0; i < cnt; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) return;
            if (it[i].kind == INPUT_INTENT_VALIDATE && parsed == 0 && m.replayable) {
                ui_label(ui, 4, 56, ui_screen_w(ui) - 8, "transmitting...",
                         UI_ALIGN_LEFT, ui_theme(ui)->fg, ui_theme(ui)->bg);
                ui_flush(ui);
                const char *stage = "";
                int rc = transmit(&m, s_samples, n, &stage);
                if (rc == 0)
                    snprintf(line, sizeof(line), "sent on %lu.%03lu MHz",
                             (unsigned long)(m.frequency_hz / 1000000u),
                             (unsigned long)(m.frequency_hz % 1000000u / 1000u));
                else
                    snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
                ui_label(ui, 4, 56, ui_screen_w(ui) - 8, line, UI_ALIGN_LEFT,
                         ui_theme(ui)->fg, ui_theme(ui)->bg);
                ui_flush(ui);
            }
        }
    }
}

void app_main(void)
{
    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    ui_t *ui = ui_create(g);
    if (!ui) { duneos_input_close(&in); gfx_close(g); duneos_exit(12); }

    int have_dir = scan_dir();

    if (have_dir != 0 || s_count == 0) {
        ui_clear(ui);
        ui_message(ui, "subghz_replay",
                   have_dir != 0 ? "no " DUNEOS_SUBGHZ_DIR : "no .sub files");
        ui_statusbar(ui, "Back");
        ui_flush(ui);
        for (;;) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int cnt = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
            if (cnt < 0) break;
            for (int i = 0; i < cnt; i++)
                if (it[i].kind == INPUT_INTENT_BACK) goto quit;
        }
        goto quit;
    }

    ui_list_t list;
    ui_list_init(&list, 0, 14, ui_screen_w(ui), ui_screen_h(ui) - 28);
    ui_list_set_items(&list, s_name_ptrs, s_count);

    ui_clear(ui);
    ui_titlebar(ui, "subghz_replay");
    ui_list_draw(ui, &list);
    ui_statusbar(ui, "OK: open   Back: exit");
    ui_flush(ui);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) break;
        bool redraw = false;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_MOVED) {
                redraw = true;
            } else if (ev == UI_LIST_CANCEL) {
                goto quit;
            } else if (ev == UI_LIST_SELECT) {
                detail(ui, &in, s_name_ptrs[list.sel]);
                ui_clear(ui);
                ui_titlebar(ui, "subghz_replay");
                ui_list_draw(ui, &list);
                ui_statusbar(ui, "OK: open   Back: exit");
                ui_flush(ui);
            }
        }
        if (redraw) ui_list_draw(ui, &list);
    }

quit:
    ui_destroy(ui);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
