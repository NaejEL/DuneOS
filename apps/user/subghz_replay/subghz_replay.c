/*
 * subghz_replay — browse Flipper ".sub" captures on the SD card, record a RAW
 * one, and replay a RAW one once on the CC1101.
 *
 * Three screens: a file browser over DUNEOS_SUBGHZ_DIR whose first entry
 * starts a recording, a record screen (band, preset, start) and a detail view
 * that parses the selection (sdk/radio/sub_file.c), shows its frequency /
 * preset / protocol, and on the transmit intent keys the RAW timing array out
 * once through the OOK/2-FSK async path (sdk/radio/libcc1101.c). BACK leaves a
 * screen, then the app.
 *
 * Recording puts the chip in async receive with the demodulated data on GDO2;
 * the kernel's RMT measures the pulse widths on /dev/lirc1 (ADR 071) and
 * sub_capture.c turns them into the RAW samples sub_file.c writes. The file is
 * written after the receiver stops, never while recording: the CC1101, the SD
 * card and the panel share one SPI bus.
 *
 * `run subghz_replay selftest` is the headless check of that path (board run):
 * it drives GDO2 through the chip, records it and compares the runs with the
 * timestamps of the toggles.
 *
 * This is a general one-shot replay of a signal the operator captured
 * themselves. The frequency it will transmit on is shown before it sends; the
 * CC1101 is an OOK / 2-FSK transceiver, not a LoRa or Meshtastic radio.
 * Region and frequency legality is the operator's responsibility.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/board.h"
#include "duneos/cc1101.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/lirc_ioctl.h"
#include "duneos/sub_capture.h"
#include "duneos/sub_file.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);
/* XSI-obsolescent, hidden by PicoLibc's headers; the kernel exports it. */
extern int usleep(unsigned int useconds);

#ifndef DUNEOS_RADIO_SPI_DEV
#error "subghz_replay needs the radio capability on a board with a raw-SPI radio"
#endif

#ifndef DUNEOS_RADIO_CAPTURE_DEV
#error "subghz_replay records on the node of a board that wires the radio's GDO2 pin"
#endif

#ifndef DUNEOS_SUBGHZ_DIR
#define DUNEOS_SUBGHZ_DIR "/sd/subghz"
#endif

#define MAX_FILES       64
#define NAME_LEN        64
#define PATH_LEN        160
#define SUB_TEXT_MAX    8192
#define SUB_MAX_SAMPLES SUB_CAPTURE_MAX_SAMPLES
#define TX_POWER        0xC0u

/* Words read from the capture node per call. */
#define DRAIN_WORDS     32
#define POLL_SLICE_MS   200
#define US_PER_MS       1000
#define US_PER_S        1000000

/* Each screen keeps its own frame: inlined into app_main they would add up. */
#define SCREEN __attribute__((noinline)) static

#define RECORD_ENTRY    "* Record new *"
#define RECORD_DIR_MODE 0755

#define SELFTEST_ARG          "selftest"
#define SELFTEST_FILE         DUNEOS_SUBGHZ_DIR "/selftest.sub"
#define SELFTEST_FREQ_HZ      433920000u
#define SELFTEST_TOGGLES      20
#define SELFTEST_HALF_MIN_US  2000u
#define SELFTEST_HALF_MAX_US  20000u
#define SELFTEST_HALF_STEP_US 4093u
#define SELFTEST_TOLERANCE_US 1000
#define SELFTEST_MATCH_MIN    18
#define SELFTEST_SETTLE_US    100000u
#define SELFTEST_TAIL_US      100000u
#define SELFTEST_ARGV_MAX     4

typedef struct {
    uint32_t    hz;
    const char *label;
} band_t;

static const band_t BANDS[] = {
    { 315000000u, "315.00" },
    { 433920000u, "433.92" },
    { 868350000u, "868.35" },
    { 915000000u, "915.00" },
};
#define BAND_COUNT   (int)(sizeof(BANDS) / sizeof(BANDS[0]))
#define BAND_DEFAULT 1

#define PRESET_DEFAULT SUB_PRESET_OOK_650

static char        s_names[MAX_FILES][NAME_LEN];
static const char *s_name_ptrs[MAX_FILES + 1];
static int         s_count;

static char    s_text[SUB_TEXT_MAX];
static int32_t s_samples[SUB_MAX_SAMPLES];

static void say(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(STDOUT_FILENO, buf, (size_t)n);
}

static int neg_errno(void)
{
    return errno ? -errno : -EIO;
}

static int scan_dir(void)
{
    s_count = 0;
    s_name_ptrs[0] = RECORD_ENTRY;
    DIR *d = opendir(DUNEOS_SUBGHZ_DIR);
    if (!d) return -1;
    struct dirent *e;
    while (s_count < MAX_FILES && (e = readdir(d)) != NULL) {
        if (!sub_is_sub_filename(e->d_name)) continue;
        snprintf(s_names[s_count], NAME_LEN, "%s", e->d_name);
        s_name_ptrs[s_count + 1] = s_names[s_count];
        s_count++;
    }
    closedir(d);
    return 0;
}

/* Read the whole file into s_text, NUL terminated. Returns 0 and sets *out_len
 * on success, -1 on failure. */
static int read_path(const char *path, int *out_len)
{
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

static int read_file(const char *name, int *out_len)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", DUNEOS_SUBGHZ_DIR, name);
    return read_path(path, out_len);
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

static void fill_cfg(cc1101_cfg_t *cfg, bool with_data_line)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->spi_dev = DUNEOS_RADIO_SPI_DEV;
    cfg->xosc_hz = DUNEOS_RADIO_XOSC_HZ;
    /* Receive never drives GDO0 (the async-TX data line, a strapping pin). */
    cfg->gdo0_pin = with_data_line ? DUNEOS_RADIO_GDO0_PIN : 0;
#if defined(DUNEOS_RADIO_RFSW_433_SW1) || defined(DUNEOS_RADIO_RFSW_315_SW1) \
    || defined(DUNEOS_RADIO_RFSW_868_SW1) || defined(DUNEOS_RADIO_RFSW_915_SW1)
    cfg->sw1_pin = DUNEOS_RADIO_SW1_PIN;
    cfg->sw2_pin = DUNEOS_RADIO_SW2_PIN;
#else
    cfg->sw1_pin = -1;
    cfg->sw2_pin = -1;
#endif
}

/* Replay `n` samples once on `hz` with `preset`'s modulation. Returns 0 or a
 * negative errno; *stage names the step that failed for the status line. */
static int transmit(const sub_meta_t *m, const int32_t *samples, size_t n,
                    const char **stage)
{
    cc1101_cfg_t cfg;
    fill_cfg(&cfg, true);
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

/* ----- receive ----------------------------------------------------------- */

typedef struct {
    cc1101_t  radio;
    int       fd;
    sub_cap_t cap;
} rx_t;

/* Configures the chip for async receive on `hz`, then opens the capture node
 * so the first sample is the first thing heard after the chip is listening. */
static int rx_begin(rx_t *rx, uint32_t hz, sub_preset_t preset, const char **stage)
{
    cc1101_cfg_t cfg;
    fill_cfg(&cfg, false);
    rx->fd = -1;
    int rc;
    *stage = "open";
    if ((rc = cc1101_open(&rx->radio, &cfg)) < 0) return rc;

    int sw1, sw2;
    if (band_switch(hz, &sw1, &sw2) == 0) {
        *stage = "rf switch";
        if ((rc = cc1101_rf_switch(&rx->radio, sw1, sw2)) < 0) goto fail;
    }
    *stage = "reset";
    if ((rc = cc1101_reset(&rx->radio)) < 0) goto fail;
    *stage = "config";
    if ((rc = cc1101_config_rx_async(&rx->radio, sub_preset_rx(preset), hz)) < 0) goto fail;

    *stage = "capture node";
    rx->fd = open(DUNEOS_RADIO_CAPTURE_DEV, O_RDONLY | O_NONBLOCK);
    if (rx->fd < 0) { rc = neg_errno(); goto fail; }

    sub_cap_init(&rx->cap, s_samples, SUB_MAX_SAMPLES);
    return 0;
fail:
    cc1101_strobe(&rx->radio, CC1101_SIDLE);
    cc1101_close(&rx->radio);
    return rc;
}

static void rx_end(rx_t *rx)
{
    if (rx->fd >= 0) close(rx->fd);
    rx->fd = -1;
    cc1101_strobe(&rx->radio, CC1101_SIDLE);
    cc1101_close(&rx->radio);
}

/* Moves every queued word into the converter; stops reading once it is full. */
static sub_cap_status_t rx_drain(rx_t *rx)
{
    uint32_t w[DRAIN_WORDS];
    while (rx->cap.status == SUB_CAP_MORE) {
        ssize_t got = read(rx->fd, w, sizeof(w));
        if (got <= 0) break;
        sub_cap_feed(&rx->cap, w, (size_t)got / sizeof(w[0]));
    }
    return rx->cap.status;
}

static int write_all(int fd, const char *buf, size_t len)
{
    size_t done = 0;
    while (done < len) {
        ssize_t w = write(fd, buf + done, len - done);
        if (w <= 0) return neg_errno();
        done += (size_t)w;
    }
    return 0;
}

/* Serialises the first `n` samples and writes them to `path`. Returns 0 or
 * -errno. */
static int save_capture(const char *path, uint32_t hz, sub_preset_t preset, size_t n)
{
    sub_meta_t m;
    memset(&m, 0, sizeof(m));
    m.frequency_hz = hz;
    m.preset       = preset;
    size_t len = 0;
    int rc = sub_serialize(&m, s_samples, n, s_text, sizeof(s_text), &len);
    if (rc < 0) return rc;

    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return neg_errno();
    rc = write_all(fd, s_text, len);
    if (close(fd) < 0 && rc == 0) rc = neg_errno();
    return rc;
}

static int make_dir(void)
{
    if (mkdir(DUNEOS_SUBGHZ_DIR, RECORD_DIR_MODE) < 0 && errno != EEXIST) return neg_errno();
    return 0;
}

static int name_taken(void *ctx, const char *name)
{
    (void)ctx;
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", DUNEOS_SUBGHZ_DIR, name);
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { close(fd); return 1; }
    return errno != ENOENT;
}

/* Saves the finished capture under the next free raw_NNN.sub. */
static int save_next(uint32_t hz, sub_preset_t preset, size_t n, char *name, size_t cap)
{
    if (n == 0) return -ENODATA;
    int rc = make_dir();
    if (rc < 0) return rc;
    rc = sub_capture_pick_name(name_taken, NULL, name, cap);
    if (rc < 0) return rc;
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", DUNEOS_SUBGHZ_DIR, name);
    return save_capture(path, hz, preset, n);
}

/* ----- screens ----------------------------------------------------------- */

static void draw_line(ui_t *ui, int y, const char *s)
{
    ui_label(ui, 4, y, ui_screen_w(ui) - 8, s, UI_ALIGN_LEFT,
             ui_theme(ui)->fg, ui_theme(ui)->bg);
}

static const char *status_word(sub_cap_status_t st)
{
    switch (st) {
    case SUB_CAP_FULL:     return "  (full)";
    case SUB_CAP_OVERFLOW: return "  (overrun)";
    case SUB_CAP_MORE:     break;
    }
    return "";
}

/* Blocks until BACK, or until the input device goes away. */
static void wait_back(duneos_input_t *in)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return;
        for (int i = 0; i < cnt; i++)
            if (it[i].kind == INPUT_INTENT_BACK) return;
    }
}

static void show_result(ui_t *ui, duneos_input_t *in, const char *line)
{
    ui_clear(ui);
    ui_titlebar(ui, "recording");
    draw_line(ui, 24, line);
    ui_statusbar(ui, "Back");
    ui_flush(ui);
    wait_back(in);
}

/* Stops, saves under the next free name and reports. */
static void record_save(ui_t *ui, duneos_input_t *in, rx_t *rx, int band,
                        sub_preset_t preset)
{
    rx_drain(rx);
    size_t n = sub_cap_finish(&rx->cap);
    rx_end(rx);
    char name[SUB_CAPTURE_NAME_MAX];
    char line[64];
    int rc = save_next(BANDS[band].hz, preset, n, name, sizeof(name));
    if (rc == 0) snprintf(line, sizeof(line), "saved %s", name);
    else if (rc == -ENODATA) snprintf(line, sizeof(line), "nothing heard");
    else snprintf(line, sizeof(line), "save failed: %d", rc);
    show_result(ui, in, line);
}

/* One recording: listens until VALIDATE (saves) or BACK (discards). */
SCREEN void record_run(ui_t *ui, duneos_input_t *in, int band, sub_preset_t preset)
{
    char line[64];
    const char *stage = "";
    rx_t rx;
    int rc = rx_begin(&rx, BANDS[band].hz, preset, &stage);
    if (rc < 0) {
        snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
        show_result(ui, in, line);
        return;
    }

    ui_clear(ui);
    ui_titlebar(ui, "recording");
    snprintf(line, sizeof(line), "%s MHz  %s", BANDS[band].label, sub_preset_short(preset));
    draw_line(ui, 24, line);
    ui_statusbar(ui, "OK: stop and save   Back: discard");
    ui_flush(ui);

    int ifd = duneos_input_fd(in);
    size_t shown = (size_t)-1;
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        FD_SET(rx.fd, &rf);
        int maxfd = ifd > rx.fd ? ifd : rx.fd;
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        int r = duneos_input_select(maxfd + 1, &rf, &tv);
        sub_cap_status_t st = rx_drain(&rx);
        if (rx.cap.n != shown) {
            shown = rx.cap.n;
            snprintf(line, sizeof(line), "%u samples%s", (unsigned)shown, status_word(st));
            draw_line(ui, 40, line);
            ui_flush(ui);
        }
        if (r <= 0 || !FD_ISSET(ifd, &rf)) continue;

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) break;
        for (int i = 0; i < cnt; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) { rx_end(&rx); return; }
            if (it[i].kind == INPUT_INTENT_VALIDATE) {
                record_save(ui, in, &rx, band, preset);
                return;
            }
        }
    }
    rx_end(&rx);
}

enum { ROW_BAND, ROW_PRESET, ROW_START, ROW_COUNT };
#define ROW_LEN 32

static void draw_record_menu(ui_t *ui, ui_list_t *list, int band, sub_preset_t preset)
{
    char rows[ROW_COUNT][ROW_LEN];
    const char *items[ROW_COUNT] = { rows[ROW_BAND], rows[ROW_PRESET], rows[ROW_START] };
    snprintf(rows[ROW_BAND], ROW_LEN, "Band: %s MHz", BANDS[band].label);
    snprintf(rows[ROW_PRESET], ROW_LEN, "Preset: %s", sub_preset_short(preset));
    snprintf(rows[ROW_START], ROW_LEN, "Start recording");
    ui_list_set_items(list, items, ROW_COUNT);
    ui_clear(ui);
    ui_titlebar(ui, "record");
    ui_list_draw(ui, list);
    ui_statusbar(ui, "OK: change / start   Back");
    ui_flush(ui);
}

SCREEN void record_menu(ui_t *ui, duneos_input_t *in)
{
    int band = BAND_DEFAULT;
    sub_preset_t preset = PRESET_DEFAULT;
    ui_list_t list;
    ui_list_init(&list, 0, 14, ui_screen_w(ui), ui_screen_h(ui) - 28);
    draw_record_menu(ui, &list, band, preset);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return;
        bool redraw = false;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return;
            if (ev == UI_LIST_MOVED) {
                redraw = true;
            } else if (ev == UI_LIST_SELECT) {
                if (list.sel == ROW_BAND) {
                    band = (band + 1) % BAND_COUNT;
                } else if (list.sel == ROW_PRESET) {
                    preset = (sub_preset_t)((preset + 1) % SUB_PRESET_COUNT);
                } else {
                    record_run(ui, in, band, preset);
                    return;
                }
                redraw = true;
            }
        }
        if (redraw) draw_record_menu(ui, &list, band, preset);
    }
}

/* The detail / transmit screen for one file. Returns when BACK is pressed. */
SCREEN void detail(ui_t *ui, duneos_input_t *in, const char *name)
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
        draw_line(ui, 24, line);
        ui_statusbar(ui, "Back");
    } else {
        sub_format_meta(&m, line, sizeof(line));
        draw_line(ui, 24, line);
        snprintf(line, sizeof(line), "%u samples%s", (unsigned)n,
                 m.replayable ? "" : "  (not replayable)");
        draw_line(ui, 40, line);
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
                draw_line(ui, 56, "transmitting...");
                ui_flush(ui);
                const char *stage = "";
                int rc = transmit(&m, s_samples, n, &stage);
                if (rc == 0)
                    snprintf(line, sizeof(line), "sent on %lu.%03lu MHz",
                             (unsigned long)(m.frequency_hz / 1000000u),
                             (unsigned long)(m.frequency_hz % 1000000u / 1000u));
                else
                    snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
                draw_line(ui, 56, line);
                ui_flush(ui);
            }
        }
    }
}

static void draw_browser(ui_t *ui, const ui_list_t *list)
{
    ui_clear(ui);
    ui_titlebar(ui, "subghz_replay");
    ui_list_draw(ui, list);
    ui_statusbar(ui, "OK: open   Back: exit");
    ui_flush(ui);
}

SCREEN void browser(ui_t *ui, duneos_input_t *in)
{
    ui_list_t list;
    ui_list_init(&list, 0, 14, ui_screen_w(ui), ui_screen_h(ui) - 28);
    scan_dir();
    ui_list_set_items(&list, s_name_ptrs, s_count + 1);
    draw_browser(ui, &list);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return;
        bool redraw = false;
        for (int i = 0; i < cnt; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_MOVED) {
                redraw = true;
            } else if (ev == UI_LIST_CANCEL) {
                return;
            } else if (ev == UI_LIST_SELECT) {
                if (list.sel == 0) {
                    record_menu(ui, in);
                    scan_dir();
                    ui_list_set_items(&list, s_name_ptrs, s_count + 1);
                } else {
                    detail(ui, in, s_name_ptrs[list.sel]);
                }
                draw_browser(ui, &list);
            }
        }
        if (redraw) ui_list_draw(ui, &list);
    }
}

/* ----- headless self-test ------------------------------------------------ */

static uint32_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * US_PER_S + (uint64_t)ts.tv_nsec / US_PER_MS);
}

static uint32_t selftest_half_us(int i)
{
    return SELFTEST_HALF_MIN_US +
           ((uint32_t)i * SELFTEST_HALF_STEP_US) %
               (SELFTEST_HALF_MAX_US - SELFTEST_HALF_MIN_US + 1u);
}

static int selftest_fail(const char *reason, int rc)
{
    say("selftest: FAIL %s (%d)\r\n", reason, rc);
    return 1;
}

static int abs_i32(int32_t v)
{
    return v < 0 ? -(int)v : (int)v;
}

/* Re-reads the saved file and checks it parses as a replayable RAW capture of
 * `n` samples. */
static int selftest_verify(size_t n)
{
    int len = 0;
    if (read_path(SELFTEST_FILE, &len) < 0) return -EIO;
    sub_meta_t m;
    size_t got = 0;
    int rc = sub_parse(s_text, (size_t)len, &m, s_samples, SUB_MAX_SAMPLES, &got);
    if (rc < 0) return rc;
    if (!m.is_raw || !m.replayable || got != n) return -EILSEQ;
    return 0;
}

/* Drives GDO2 through the chip: SELFTEST_TOGGLES edges, each stamped when the
 * write returned, then one more stamp for the end of the last half-period. */
static int selftest_drive(rx_t *rx, uint32_t *ts)
{
    int rc = cc1101_force_gdo2(&rx->radio, 0);
    if (rc < 0) return rc;
    usleep(SELFTEST_SETTLE_US);
    rx_drain(rx);
    sub_cap_init(&rx->cap, s_samples, SUB_MAX_SAMPLES);

    for (int i = 0; i < SELFTEST_TOGGLES; i++) {
        rc = cc1101_force_gdo2(&rx->radio, (i % 2) == 0);
        if (rc < 0) return rc;
        ts[i] = now_us();
        usleep(selftest_half_us(i));
    }
    ts[SELFTEST_TOGGLES] = now_us();
    usleep(SELFTEST_TAIL_US);
    rx_drain(rx);
    return 0;
}

/* Run k lies between toggle k and k+1, and the first toggle raises the line:
 * even runs are pulses. */
static int selftest_match(size_t n, const uint32_t *ts)
{
    int matched = 0;
    for (int i = 0; i < SELFTEST_TOGGLES && (size_t)i < n; i++) {
        bool pulse_ok = (s_samples[i] > 0) == ((i % 2) == 0);
        int diff = abs_i32(s_samples[i]) - (int)(ts[i + 1] - ts[i]);
        if (pulse_ok && abs_i32(diff) <= SELFTEST_TOLERANCE_US) matched++;
    }
    return matched;
}

SCREEN int selftest(void)
{
    rx_t rx;
    const char *stage = "";
    int rc = rx_begin(&rx, SELFTEST_FREQ_HZ, PRESET_DEFAULT, &stage);
    if (rc < 0) return selftest_fail(stage, rc);

#ifdef DUNEOS_IR_DEV
    int remote = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (remote < 0) {
        rc = neg_errno();
        rx_end(&rx);
        return selftest_fail("lirc0 open beside lirc1", rc);
    }
#endif

    uint32_t ts[SELFTEST_TOGGLES + 1];
    rc = selftest_drive(&rx, ts);
    size_t n = sub_cap_finish(&rx.cap);
    int matched = rc == 0 ? selftest_match(n, ts) : 0;

    rx_end(&rx);
#ifdef DUNEOS_IR_DEV
    close(remote);
#endif
    if (rc < 0) return selftest_fail("force gdo2", rc);

    if ((rc = make_dir()) < 0) return selftest_fail("mkdir", rc);
    if ((rc = save_capture(SELFTEST_FILE, SELFTEST_FREQ_HZ, PRESET_DEFAULT, n)) < 0)
        return selftest_fail("save", rc);
    if ((rc = selftest_verify(n)) < 0) return selftest_fail("re-read", rc);
    if (matched < SELFTEST_MATCH_MIN) {
        say("selftest: FAIL matched=%d of %d runs=%u\r\n", matched, SELFTEST_TOGGLES,
            (unsigned)n);
        return 1;
    }
    say("selftest: ok runs=%u matched=%d file=%s\r\n", (unsigned)n, matched, SELFTEST_FILE);
    return 0;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[SELFTEST_ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, SELFTEST_ARGV_MAX);
    (void)cwd;
    if (argc > 1 && strcmp(argv[1], SELFTEST_ARG) == 0) duneos_exit(selftest());

    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    ui_t *ui = ui_create(g);
    if (!ui) { duneos_input_close(&in); gfx_close(g); duneos_exit(12); }

    browser(ui, &in);

    ui_destroy(ui);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
