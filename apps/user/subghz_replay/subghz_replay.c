/*
 * subghz_replay — browse Flipper ".sub" captures on the SD card, record a RAW
 * one, and replay it on the CC1101.
 *
 * Three screens: a file browser over DUNEOS_SUBGHZ_DIR whose first entry
 * starts a recording, a record screen (frequency, preset, RSSI threshold,
 * start) and a detail view that parses the selection (sdk/radio/sub_file.c),
 * shows its frequency / preset / protocol, and on the transmit intent keys the
 * RAW timing array out once. BACK leaves a screen, then the app.
 *
 * Recording puts the chip in async receive with the demodulated data on GDO2;
 * the kernel's RMT measures the pulse widths on /dev/lirc1 (ADR 071). With no
 * carrier that output is noise, so the app polls the chip's RSSI and keeps
 * words only while it is at or above the threshold (sub_gate); the rest is
 * drained and dropped. The kernel wakes the app every 128 words, so the ring is
 * emptied well inside its capacity. The file is written after the receiver
 * stops, never while recording: the CC1101, the SD card and the panel share one
 * SPI bus.
 *
 * Replay writes the whole sample array to /dev/lirc1 opened for writing: the
 * kernel's RMT keys GDO0 with 1 us ticks (ADR 071), so the timing does not
 * depend on this task. A capture that looks like a rolling code is sent only
 * after the app has explained the risk and been asked a second time.
 *
 * `run subghz_replay selftest | noisetest | txtest` are the headless board
 * checks: GDO2 driven through the chip and recorded, ten seconds of receive in
 * noise, and a timed transmission.
 *
 * The frequency a transmission goes out on is shown before it is sent. The
 * CC1101 is an OOK / 2-FSK transceiver, not a LoRa or Meshtastic radio. Local
 * radio rules are the operator's responsibility.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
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
#include "duneos/sub_rolling.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);
/* XSI-obsolescent, hidden by PicoLibc's headers; the kernel exports it. */
extern int usleep(unsigned int useconds);

#ifndef DUNEOS_RADIO_SPI_DEV
#error "subghz_replay needs the radio capability on a board with a raw-SPI radio"
#endif

#ifndef DUNEOS_RADIO_RX_DEV
#error "subghz_replay records on the node of a board that wires the radio's GDO2 pin"
#endif

#ifndef DUNEOS_SUBGHZ_DIR
#define DUNEOS_SUBGHZ_DIR "/sd/subghz"
#endif

#define MAX_FILES       64
#define NAME_LEN        256
#define PATH_LEN        (NAME_LEN + 32)
#define SUB_MAX_SAMPLES SUB_CAPTURE_MAX_SAMPLES
#define READ_CHUNK      1024
#define WRITE_CHUNK     2048

/* TX power byte: 0 keeps the preset's own (+10 dBm at 433 MHz). The lowest
 * recommended PATABLE values of SWRS061 (-30 dBm) serve the headless test. */
#define TX_POWER_PRESET   0
#define TX_POWER_LOWEST_433 0x12
#define TX_POWER_LOWEST_868 0x03

/* Words read from the capture node per call; the gate adds at most its history
 * and one gap marker. */
#define DRAIN_WORDS     128
#define GATE_OUT_WORDS  (DRAIN_WORDS + SUB_GATE_HIST + 2)
#define POLL_SLICE_MS   20
#define US_PER_MS       1000
#define US_PER_S        1000000

/* The CC1101 stays in TX for its calibration before the data line is keyed. */
#define TX_CAL_US       3000u

/* Each screen keeps its own frame: inlined into app_main they would add up. */
#define SCREEN __attribute__((noinline)) static

#define RECORD_ENTRY    "* Record new *"
#define RECORD_DIR_MODE 0755

#define SELFTEST_ARG          "selftest"
#define NOISETEST_ARG         "noisetest"
#define TXTEST_ARG            "txtest"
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

#define NOISETEST_SECONDS     10
#define TXTEST_SAMPLES        5000
#define TXTEST_TOLERANCE_PCT  1
#define TXTEST_OUT_OF_BAND_HZ 500000000u

typedef struct {
    int         rssi_dbm;
    const char *label;
} thresh_t;

static const thresh_t THRESHOLDS[] = {
    { -90, "-90 dBm" }, { -80, "-80 dBm" }, { -70, "-70 dBm" },
    { -60, "-60 dBm" }, { -50, "-50 dBm" },
};
#define THRESH_COUNT   (int)(sizeof(THRESHOLDS) / sizeof(THRESHOLDS[0]))
#define THRESH_DEFAULT 1

#define GATE_HOLD_US   300000u
#define GATE_PRE_US    8000u

static const uint32_t FREQ_STEPS_HZ[] = { 1000u, 10000u, 100000u, 1000000u };
#define FREQ_STEP_COUNT   (int)(sizeof(FREQ_STEPS_HZ) / sizeof(FREQ_STEPS_HZ[0]))
#define FREQ_MIN_HZ       300000000u
#define FREQ_MAX_HZ       928000000u
#define FREQ_DEFAULT_HZ   433920000u

#define PRESET_DEFAULT SUB_PRESET_OOK_650

/* Everything big lives on the heap: the 64 KiB sample array and the file list
 * would not fit the app's data pool. */
typedef struct {
    int32_t  samples[SUB_MAX_SAMPLES];
    char     names[MAX_FILES][NAME_LEN];
} bufs_t;

static bufs_t     *s_b;
static const char *s_name_ptrs[MAX_FILES + 1];
static int         s_count;

static void say(const char *fmt, ...)
{
    char buf[160];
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
        if (strlen(e->d_name) >= NAME_LEN) continue;
        strcpy(s_b->names[s_count], e->d_name);
        s_name_ptrs[s_count + 1] = s_b->names[s_count];
        s_count++;
    }
    closedir(d);
    return 0;
}

/* Reads `path` through the chunked parser: no whole-file buffer, so a file of
 * any size reads in READ_CHUNK bytes of stack. */
static int read_path(const char *path, sub_meta_t *m, size_t *n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return neg_errno();
    sub_parser_t *p = malloc(sizeof(*p));
    char *chunk = malloc(READ_CHUNK);
    if (!p || !chunk) {
        free(p);
        free(chunk);
        close(fd);
        return -ENOMEM;
    }
    sub_parser_init(p, m, s_b->samples, SUB_MAX_SAMPLES);
    int rc = 0;
    for (;;) {
        ssize_t got = read(fd, chunk, READ_CHUNK);
        if (got < 0) { rc = neg_errno(); break; }
        if (got == 0) break;
        sub_parser_feed(p, chunk, (size_t)got);
    }
    close(fd);
    if (rc == 0) rc = sub_parser_finish(p, n);
    free(chunk);
    free(p);
    return rc;
}

static int read_file(const char *name, sub_meta_t *m, size_t *n)
{
    char path[PATH_LEN];
    snprintf(path, sizeof(path), "%s/%s", DUNEOS_SUBGHZ_DIR, name);
    return read_path(path, m, n);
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

static void fill_cfg(cc1101_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->spi_dev = DUNEOS_RADIO_SPI_DEV;
    cfg->xosc_hz = DUNEOS_RADIO_XOSC_HZ;
    /* Neither direction drives GDO0 as a GPIO: receive leaves it alone and
     * transmit keys it from the kernel's RMT through /dev/lirc1. */
    cfg->gdo0_pin = 0;
#if defined(DUNEOS_RADIO_RFSW_433_SW1) || defined(DUNEOS_RADIO_RFSW_315_SW1) \
    || defined(DUNEOS_RADIO_RFSW_868_SW1) || defined(DUNEOS_RADIO_RFSW_915_SW1)
    cfg->sw1_pin = DUNEOS_RADIO_SW1_PIN;
    cfg->sw2_pin = DUNEOS_RADIO_SW2_PIN;
#else
    cfg->sw1_pin = -1;
    cfg->sw2_pin = -1;
#endif
}

static bool in_chip_band(uint32_t hz)
{
    uint32_t w;
    return cc1101_freq_word(DUNEOS_RADIO_XOSC_HZ, hz, &w) == 0;
}

static void samples_to_words(uint32_t *w, size_t n)
{
    int32_t *s = (int32_t *)w;
    for (size_t i = 0; i < n; i++) {
        int32_t v = s[i];
        w[i] = v >= 0 ? (LIRC_MODE2_PULSE | (uint32_t)v)
                      : (LIRC_MODE2_SPACE | (uint32_t)(-v));
    }
}

static void words_to_samples(int32_t *s, size_t n)
{
    const uint32_t *w = (const uint32_t *)s;
    for (size_t i = 0; i < n; i++) {
        uint32_t v = LIRC_VALUE(w[i]);
        s[i] = LIRC_IS_PULSE(w[i]) ? (int32_t)v : -(int32_t)v;
    }
}

/* Replay the first `n` samples of s_b once on m's frequency and modulation.
 * Returns 0 or a negative errno; *stage names the step that failed. Nothing is
 * sent when the frequency is outside the chip's bands (-EINVAL). *sent_us (optional) gets the time the
 * write() took. */
static int transmit(const sub_meta_t *m, size_t n, uint8_t power, const char **stage,
                    uint32_t *sent_us)
{
    *stage = "frequency";
    if (!in_chip_band(m->frequency_hz)) return -EINVAL;

    cc1101_cfg_t cfg;
    fill_cfg(&cfg);
    cc1101_t radio;
    int rc, fd = -1;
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
    if (m->preset == SUB_PRESET_CUSTOM) {
        cc1101_reg_t regs[CC1101_LAST_CONFIG_REG + 1];
        uint8_t pa[CC1101_PATABLE_MAX];
        size_t nr;
        if ((rc = sub_custom_decode(m, regs, sizeof(regs) / sizeof(regs[0]), &nr, pa)) < 0)
            goto done;
        rc = cc1101_config_custom_tx(&radio, regs, nr, pa);
    } else {
        rc = cc1101_config_tx_preset(&radio, sub_preset_rx(m->preset), power);
    }
    if (rc < 0) goto done;
    *stage = "freq";
    if ((rc = cc1101_set_freq(&radio, m->frequency_hz)) < 0) goto done;

    /* The RMT claims GDO0 (low) when the node opens; the chip then enters TX
     * with the data line idle. */
    *stage = "transmit node";
    fd = open(DUNEOS_RADIO_RX_DEV, O_WRONLY);
    if (fd < 0) { rc = neg_errno(); goto done; }
    *stage = "tx";
    if ((rc = cc1101_strobe(&radio, CC1101_STX)) < 0) goto done;
    usleep(TX_CAL_US);

    samples_to_words((uint32_t *)s_b->samples, n);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    ssize_t w = write(fd, s_b->samples, n * sizeof(uint32_t));
    clock_gettime(CLOCK_MONOTONIC, &t1);
    rc = w < 0 ? neg_errno() : 0;
    words_to_samples(s_b->samples, n);
    if (sent_us)
        *sent_us = (uint32_t)((uint64_t)(t1.tv_sec - t0.tv_sec) * US_PER_S +
                              (uint64_t)(t1.tv_nsec - t0.tv_nsec) / US_PER_MS);
done:
    if (fd >= 0) close(fd);
    cc1101_strobe(&radio, CC1101_SIDLE);
    cc1101_close(&radio);
    return rc;
}

/* ----- receive ----------------------------------------------------------- */

typedef struct {
    cc1101_t   radio;
    int        fd;
    sub_cap_t  cap;
    sub_gate_t gate;
    bool       gated;
    unsigned   ring_overflows;
    unsigned   words;
    int        rssi_dbm;
} rx_t;

/* Configures the chip for async receive on `hz`, then opens the capture node
 * so the first sample is the first thing heard after the chip is listening. */
static int rx_begin(rx_t *rx, uint32_t hz, sub_preset_t preset, const char **stage)
{
    cc1101_cfg_t cfg;
    fill_cfg(&cfg);
    memset(&rx->gate, 0, sizeof(rx->gate));
    rx->fd = -1;
    rx->ring_overflows = 0;
    rx->words = 0;
    rx->rssi_dbm = -128;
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
    if (preset == SUB_PRESET_CUSTOM) { rc = -ENOTSUP; goto fail; }
    if ((rc = cc1101_config_rx_async(&rx->radio, sub_preset_rx(preset), hz)) < 0) goto fail;

    *stage = "capture node";
    rx->fd = open(DUNEOS_RADIO_RX_DEV, O_RDONLY | O_NONBLOCK);
    if (rx->fd < 0) { rc = neg_errno(); goto fail; }

    sub_cap_init(&rx->cap, s_b->samples, SUB_MAX_SAMPLES);
    rx->gated = false;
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

/* A missed poll (the SPI bus is busy with the panel) keeps the last reading. */
static void rx_poll_rssi(rx_t *rx)
{
    uint8_t raw;
    if (cc1101_read_rssi_raw(&rx->radio, &raw) != 0) return;
    rx->rssi_dbm = cc1101_rssi_dbm(raw);
    if (rx->gated) sub_gate_poll(&rx->gate, rx->rssi_dbm);
}

/* Moves every queued word to the converter (through the gate when armed);
 * stops reading once the sample array is full. */
static void rx_drain(rx_t *rx)
{
    uint32_t w[DRAIN_WORDS];
    uint32_t kept[GATE_OUT_WORDS];
    while (rx->cap.status == SUB_CAP_MORE) {
        ssize_t got = read(rx->fd, w, sizeof(w));
        if (got <= 0) break;
        size_t n = (size_t)got / sizeof(w[0]);
        rx->words += (unsigned)n;
        for (size_t i = 0; i < n; i++)
            if (LIRC_IS_OVERFLOW(w[i])) rx->ring_overflows++;
        if (rx->gated) {
            size_t k = sub_gate_filter(&rx->gate, w, n, kept, GATE_OUT_WORDS);
            sub_cap_feed(&rx->cap, kept, k);
        } else {
            sub_cap_feed(&rx->cap, w, n);
        }
    }
}

typedef struct {
    int    fd;
    size_t len;
    char   buf[WRITE_CHUNK];
    int    rc;
} file_sink_t;

static int sink_flush(file_sink_t *s)
{
    size_t done = 0;
    while (s->rc == 0 && done < s->len) {
        ssize_t w = write(s->fd, s->buf + done, s->len - done);
        if (w <= 0) s->rc = neg_errno();
        else done += (size_t)w;
    }
    s->len = 0;
    return s->rc;
}

static int file_sink(void *ctx, const char *b, size_t n)
{
    file_sink_t *s = ctx;
    if (s->len + n > sizeof(s->buf) && sink_flush(s) < 0) return s->rc;
    memcpy(s->buf + s->len, b, n);
    s->len += n;
    return 0;
}

/* Serialises the first `n` samples and writes them to `path`. Returns 0 or
 * -errno. */
static int save_capture(const char *path, uint32_t hz, sub_preset_t preset, size_t n)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    file_sink_t *s = calloc(1, sizeof(*s));
    if (!m || !s) { free(m); free(s); return -ENOMEM; }
    m->frequency_hz = hz;
    m->preset       = preset;
    m->is_raw       = true;
    strcpy(m->protocol, "RAW");

    s->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    int rc;
    if (s->fd < 0) {
        rc = neg_errno();
    } else {
        rc = sub_serialize_to(m, s_b->samples, n, file_sink, s);
        if (rc == 0) rc = sink_flush(s);
        if (close(s->fd) < 0 && rc == 0) rc = neg_errno();
    }
    free(m);
    free(s);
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

static void fmt_freq(char *out, size_t cap, uint32_t hz)
{
    snprintf(out, cap, "%lu.%03lu MHz", (unsigned long)(hz / 1000000u),
             (unsigned long)(hz % 1000000u / 1000u));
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
static void record_save(ui_t *ui, duneos_input_t *in, rx_t *rx, uint32_t hz,
                        sub_preset_t preset)
{
    rx_drain(rx);
    size_t n = sub_cap_finish(&rx->cap);
    rx_end(rx);
    char name[SUB_CAPTURE_NAME_MAX];
    char line[64];
    int rc = save_next(hz, preset, n, name, sizeof(name));
    if (rc == 0) snprintf(line, sizeof(line), "saved %s", name);
    else if (rc == -ENODATA) snprintf(line, sizeof(line), "nothing heard");
    else snprintf(line, sizeof(line), "save failed: %d", rc);
    show_result(ui, in, line);
}

/* One recording: listens until VALIDATE (saves) or BACK (discards). */
SCREEN void record_run(ui_t *ui, duneos_input_t *in, uint32_t hz, sub_preset_t preset,
                       int thresh)
{
    char line[64];
    const char *stage = "";
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) { show_result(ui, in, "out of memory"); return; }
    int rc = rx_begin(rx, hz, preset, &stage);
    if (rc < 0) {
        snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
        show_result(ui, in, line);
        free(rx);
        return;
    }
    sub_gate_init(&rx->gate, THRESHOLDS[thresh].rssi_dbm, GATE_HOLD_US, GATE_PRE_US);
    rx->gated = true;

    ui_clear(ui);
    ui_titlebar(ui, "recording");
    char fq[24];
    fmt_freq(fq, sizeof(fq), hz);
    snprintf(line, sizeof(line), "%s  %s  >= %s", fq, sub_preset_short(preset),
             THRESHOLDS[thresh].label);
    draw_line(ui, 24, line);
    ui_statusbar(ui, "OK: stop+save  Back: discard");
    ui_flush(ui);

    int ifd = duneos_input_fd(in);
    size_t shown_n = (size_t)-1;
    int shown_rssi = 1000;
    for (;;) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(ifd, &rf);
        FD_SET(rx->fd, &rf);
        int maxfd = ifd > rx->fd ? ifd : rx->fd;
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        int r = duneos_input_select(maxfd + 1, &rf, &tv);
        rx_poll_rssi(rx);
        rx_drain(rx);
        if (rx->cap.n != shown_n || rx->rssi_dbm != shown_rssi) {
            shown_n = rx->cap.n;
            shown_rssi = rx->rssi_dbm;
            snprintf(line, sizeof(line), "%u samples%s", (unsigned)shown_n,
                     rx->cap.status == SUB_CAP_FULL ? "  (full)" : "");
            draw_line(ui, 40, line);
            snprintf(line, sizeof(line), "RSSI %d dBm  gaps %u", shown_rssi,
                     rx->ring_overflows);
            draw_line(ui, 56, line);
            ui_flush(ui);
        }
        if (r <= 0 || !FD_ISSET(ifd, &rf)) continue;

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) break;
        for (int i = 0; i < cnt; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) { rx_end(rx); free(rx); return; }
            if (it[i].kind == INPUT_INTENT_VALIDATE) {
                record_save(ui, in, rx, hz, preset);
                free(rx);
                return;
            }
        }
    }
    rx_end(rx);
    free(rx);
}

/* Free frequency entry: PREV/NEXT step it, OK changes the step, BACK accepts. */
SCREEN uint32_t freq_edit(ui_t *ui, duneos_input_t *in, uint32_t hz)
{
    int step = 1;
    for (;;) {
        char line[64], fq[24];
        fmt_freq(fq, sizeof(fq), hz);
        ui_clear(ui);
        ui_titlebar(ui, "frequency");
        draw_line(ui, 24, fq);
        snprintf(line, sizeof(line), "step %lu kHz", (unsigned long)(FREQ_STEPS_HZ[step] / 1000u));
        draw_line(ui, 40, line);
        ui_statusbar(ui, "Turn: tune  OK: step  Back: done");
        ui_flush(ui);

        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) return hz;
        for (int i = 0; i < cnt; i++) {
            uint32_t d = FREQ_STEPS_HZ[step];
            if (it[i].kind == INPUT_INTENT_BACK) return hz;
            if (it[i].kind == INPUT_INTENT_VALIDATE) step = (step + 1) % FREQ_STEP_COUNT;
            if (it[i].kind == INPUT_INTENT_NEXT && hz + d <= FREQ_MAX_HZ) hz += d;
            if (it[i].kind == INPUT_INTENT_PREV && hz >= FREQ_MIN_HZ + d) hz -= d;
        }
        while (!in_chip_band(hz) && hz < FREQ_MAX_HZ) hz += 1000u;
    }
}

enum { ROW_FREQ, ROW_PRESET, ROW_THRESH, ROW_START, ROW_COUNT };
#define ROW_LEN 32

static void draw_record_menu(ui_t *ui, ui_list_t *list, uint32_t hz, sub_preset_t preset,
                             int thresh)
{
    char rows[ROW_COUNT][ROW_LEN];
    const char *items[ROW_COUNT] = { rows[ROW_FREQ], rows[ROW_PRESET], rows[ROW_THRESH],
                                     rows[ROW_START] };
    char fq[24];
    fmt_freq(fq, sizeof(fq), hz);
    snprintf(rows[ROW_FREQ], ROW_LEN, "Freq: %s", fq);
    snprintf(rows[ROW_PRESET], ROW_LEN, "Preset: %s", sub_preset_short(preset));
    snprintf(rows[ROW_THRESH], ROW_LEN, "RSSI min: %s", THRESHOLDS[thresh].label);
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
    uint32_t hz = FREQ_DEFAULT_HZ;
    int thresh = THRESH_DEFAULT;
    sub_preset_t preset = PRESET_DEFAULT;
    ui_list_t list;
    ui_list_init(&list, 0, 14, ui_screen_w(ui), ui_screen_h(ui) - 28);
    draw_record_menu(ui, &list, hz, preset, thresh);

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
                if (list.sel == ROW_FREQ) {
                    hz = freq_edit(ui, in, hz);
                } else if (list.sel == ROW_PRESET) {
                    preset = (sub_preset_t)((preset + 1) % SUB_PRESET_COUNT);
                } else if (list.sel == ROW_THRESH) {
                    thresh = (thresh + 1) % THRESH_COUNT;
                } else {
                    record_run(ui, in, hz, preset, thresh);
                    return;
                }
                redraw = true;
            }
        }
        if (redraw) draw_record_menu(ui, &list, hz, preset, thresh);
    }
}

/* The detail / transmit screen for one file. Returns when BACK is pressed. */
SCREEN void detail(ui_t *ui, duneos_input_t *in, const char *name)
{
    ui_clear(ui);
    ui_titlebar(ui, name);

    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) { draw_line(ui, 24, "out of memory"); ui_flush(ui); wait_back(in); return; }
    size_t n = 0;
    char line[64];

    int parsed = read_file(name, m, &n);
    if (parsed == 0 && m->is_raw) m->rolling_code = sub_is_rolling_code(s_b->samples, n);
    bool warned = false;

    if (parsed != 0) {
        snprintf(line, sizeof(line), "unreadable (%d)", parsed);
        draw_line(ui, 24, line);
        ui_statusbar(ui, "Back");
    } else {
        sub_format_meta(m, line, sizeof(line));
        draw_line(ui, 24, line);
        snprintf(line, sizeof(line), "%u samples%s", (unsigned)n,
                 m->replayable ? "" : "  (not replayable)");
        draw_line(ui, 40, line);
        ui_statusbar(ui, m->replayable ? "OK: transmit once   Back" : "Back");
    }
    ui_flush(ui);

    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int cnt = duneos_input_read(in, it, INPUT_INTENT_BATCH_MAX);
        if (cnt < 0) break;
        bool leave = false;
        for (int i = 0; i < cnt; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) { leave = true; break; }
            if (it[i].kind == INPUT_INTENT_VALIDATE && parsed == 0 && m->replayable) {
                char fq[24];
                if (m->rolling_code && !warned) {
                    warned = true;
                    draw_line(ui, 56, "Rolling code: replay rarely works");
                    draw_line(ui, 72, "and can desync the remote.");
                    draw_line(ui, 88, "OK again to send, Back to cancel");
                    ui_flush(ui);
                    continue;
                }
                fmt_freq(fq, sizeof(fq), m->frequency_hz);
                snprintf(line, sizeof(line), "transmitting on %s", fq);
                draw_line(ui, 56, line);
                ui_flush(ui);
                const char *stage = "";
                int rc = transmit(m, n, TX_POWER_PRESET, &stage, NULL);
                if (rc == 0) snprintf(line, sizeof(line), "sent on %s", fq);
                else if (rc == -EINVAL && strcmp(stage, "frequency") == 0)
                    snprintf(line, sizeof(line), "%s is out of range", fq);
                else snprintf(line, sizeof(line), "%s failed: %d", stage, rc);
                draw_line(ui, 56, line);
                ui_flush(ui);
            }
        }
        if (leave) break;
    }
    free(m);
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

/* ----- headless checks --------------------------------------------------- */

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
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) return -ENOMEM;
    size_t got = 0;
    int rc = read_path(SELFTEST_FILE, m, &got);
    bool ok = rc == 0 && m->is_raw && m->replayable && got == n;
    free(m);
    if (rc < 0) return rc;
    return ok ? 0 : -EILSEQ;
}

/* Drives GDO2 through the chip: SELFTEST_TOGGLES edges, each stamped when the
 * write returned, then one more stamp for the end of the last half-period. */
static int selftest_drive(rx_t *rx, uint32_t *ts)
{
    int rc = cc1101_force_gdo2(&rx->radio, 0);
    if (rc < 0) return rc;
    usleep(SELFTEST_SETTLE_US);
    rx_drain(rx);
    sub_cap_init(&rx->cap, s_b->samples, SUB_MAX_SAMPLES);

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
        bool pulse_ok = (s_b->samples[i] > 0) == ((i % 2) == 0);
        int diff = abs_i32(s_b->samples[i]) - (int)(ts[i + 1] - ts[i]);
        if (pulse_ok && abs_i32(diff) <= SELFTEST_TOLERANCE_US) matched++;
    }
    return matched;
}

SCREEN int selftest(void)
{
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) return selftest_fail("memory", -ENOMEM);
    const char *stage = "";
    int rc = rx_begin(rx, SELFTEST_FREQ_HZ, PRESET_DEFAULT, &stage);
    if (rc < 0) { free(rx); return selftest_fail(stage, rc); }

#ifdef DUNEOS_IR_DEV
    int remote = open(DUNEOS_IR_DEV, O_RDONLY | O_NONBLOCK);
    if (remote < 0) {
        rc = neg_errno();
        rx_end(rx);
        free(rx);
        return selftest_fail("lirc0 open beside lirc1", rc);
    }
#endif

    uint32_t ts[SELFTEST_TOGGLES + 1];
    rc = selftest_drive(rx, ts);
    size_t n = sub_cap_finish(&rx->cap);
    int matched = rc == 0 ? selftest_match(n, ts) : 0;

    rx_end(rx);
    free(rx);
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

/* Ten seconds of receive at 433.92 MHz OOK650 with no signal, the app draining
 * every 20 ms and the RSSI gate off: the kernel ring must hold the slicer's
 * noise with room to spare. */
SCREEN int noisetest(void)
{
    rx_t *rx = malloc(sizeof(*rx));
    if (!rx) { say("noisetest: FAIL memory\r\n"); return 1; }
    const char *stage = "";
    int rc = rx_begin(rx, SELFTEST_FREQ_HZ, PRESET_DEFAULT, &stage);
    if (rc < 0) {
        free(rx);
        say("noisetest: FAIL %s (%d)\r\n", stage, rc);
        return 1;
    }
    uint32_t start = now_us();
    uint32_t end = start + (uint32_t)NOISETEST_SECONDS * US_PER_S;
    uint32_t w[DRAIN_WORDS];
    while ((int32_t)(end - now_us()) > 0) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(rx->fd, &rf);
        struct timeval tv = { 0, POLL_SLICE_MS * US_PER_MS };
        select(rx->fd + 1, &rf, NULL, NULL, &tv);
        for (;;) {
            ssize_t got = read(rx->fd, w, sizeof(w));
            if (got <= 0) break;
            size_t n = (size_t)got / sizeof(w[0]);
            rx->words += (unsigned)n;
            for (size_t i = 0; i < n; i++)
                if (LIRC_IS_OVERFLOW(w[i])) rx->ring_overflows++;
        }
    }
    uint32_t elapsed = now_us() - start;
    unsigned overflows = rx->ring_overflows, words = rx->words;
    rx_end(rx);
    free(rx);
    say("noisetest: %s overflows=%u words=%u edges_per_s=%lu\r\n",
        overflows == 0 ? "ok" : "FAIL", overflows, words,
        (unsigned long)((uint64_t)words * US_PER_S / (elapsed ? elapsed : 1)));
    return overflows == 0 ? 0 : 1;
}

/* A blocking transmission of 5000 samples at the lowest PATABLE power, timed
 * around the write; then a frequency outside the chip's bands, which must be
 * refused with nothing sent. */
SCREEN int txtest(void)
{
    sub_meta_t *m = calloc(1, sizeof(*m));
    if (!m) { say("txtest: FAIL memory\r\n"); return 1; }
    m->frequency_hz = SELFTEST_FREQ_HZ;
    m->preset       = PRESET_DEFAULT;
    m->is_raw       = true;
    strcpy(m->protocol, "RAW");

    uint64_t total = 0;
    for (int i = 0; i < TXTEST_SAMPLES; i++) {
        int32_t d = 200 + (i * 37) % 600;
        s_b->samples[i] = (i % 2 == 0) ? d : -d;
        total += (uint64_t)d;
    }
    const char *stage = "";
    uint32_t sent = 0;
    int rc = transmit(m, TXTEST_SAMPLES, TX_POWER_LOWEST_433, &stage, &sent);
    if (rc < 0) { say("txtest: FAIL %s (%d)\r\n", stage, rc); free(m); return 1; }
    int64_t diff = (int64_t)sent - (int64_t)total;
    if (diff < 0) diff = -diff;
    bool timing_ok = diff * 100 <= (int64_t)total * TXTEST_TOLERANCE_PCT;

    m->frequency_hz = TXTEST_OUT_OF_BAND_HZ;
    int rc2 = transmit(m, TXTEST_SAMPLES, TX_POWER_LOWEST_433, &stage, NULL);
    free(m);
    bool refused = rc2 == -EINVAL;
    say("txtest: %s samples=%d expected_us=%lu measured_us=%lu out_of_band=%d\r\n",
        (timing_ok && refused) ? "ok" : "FAIL", TXTEST_SAMPLES, (unsigned long)total,
        (unsigned long)sent, rc2);
    return (timing_ok && refused) ? 0 : 1;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[SELFTEST_ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, SELFTEST_ARGV_MAX);
    (void)cwd;

    s_b = malloc(sizeof(*s_b));
    if (!s_b) duneos_exit(13);

    if (argc > 1 && strcmp(argv[1], SELFTEST_ARG) == 0) duneos_exit(selftest());
    if (argc > 1 && strcmp(argv[1], NOISETEST_ARG) == 0) duneos_exit(noisetest());
    if (argc > 1 && strcmp(argv[1], TXTEST_ARG) == 0) duneos_exit(txtest());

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
