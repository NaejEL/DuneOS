/*
 * nfc — read ISO14443 cards with a PN532, save them as Flipper ".nfc" files,
 * manage the saved list, clone a saved Classic dump onto a magic card and
 * serve a saved NDEF message as a Type 4 tag.
 *
 * Menu: Read, Saved, Write to magic card, Emulate NDEF. Read polls for a card (type A, then FeliCa and type B,
 * shown only), reads a type A card as far as it can through the read state
 * machine of sdk/nfc/nfc_reader.c — one PN532 exchange per step, so BACK
 * stops a long dictionary run within one exchange — and offers Save. Saved
 * lists /sd/nfc, the .nfc files; a file opens on its info screen, where the action menu
 * renames it, deletes it (after a confirmation) or shows its NDEF records.
 *
 * Only the Write screen writes a tag, through sdk/nfc/nfc_write.c, after a
 * confirmation that shows the source and the target UID; Read never does. The
 * key dictionary is the built-in list of public default keys, then /sd/nfc/assets/mf_classic_dict_user.nfc, then
 * /sd/nfc/assets/mf_classic_dict.nfc, each read line by line off the card.
 *
 * A Wi-Fi record's network key is drawn on the NDEF screen and goes nowhere
 * else: this app has no log call at all.
 *
 * `run nfc probe` is the headless check for a board run: it prints the PN532
 * firmware line and, if a card is in the field within two seconds, its type
 * and UID length (never the UID) to stdout, then exits 0, or 1 when the chip
 * did not answer. It draws nothing.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "duneos/bin_args.h"
#include "duneos/board.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/nfc_dict.h"
#include "duneos/nfc_emulate.h"
#include "duneos/nfc_file.h"
#include "duneos/nfc_names.h"
#include "duneos/nfc_ndef.h"
#include "duneos/nfc_probe.h"
#include "duneos/nfc_reader.h"
#include "duneos/nfc_write.h"
#include "duneos/pn532.h"
#include "duneos/ui.h"
#include "duneos/ui_action_menu.h"
#include "duneos/ui_pager.h"
#include "duneos/ui_text_entry.h"

extern void duneos_exit(int code);
extern int usleep(unsigned int useconds);

#ifndef DUNEOS_NFC_I2C_DEV
#error "nfc needs the nfc capability on a board with a PN532"
#endif

#ifdef DUNEOS_NFC_RESET_PIN
#define NFC_RESET_PIN DUNEOS_NFC_RESET_PIN
#else
#define NFC_RESET_PIN (-1)
#endif

#define SCREEN __attribute__((noinline)) static

#define ASSETS_DIR      NFC_DIR "/assets"
#define DICT_USER_PATH  ASSETS_DIR "/mf_classic_dict_user.nfc"
#define DICT_SYSTEM_PATH ASSETS_DIR "/mf_classic_dict.nfc"

#define MAX_FILES   48
#define POLL_SLICE_MS 100u
#define A_SLICES    4
#define OTHER_SLICES 1
#define PAUSE_US    20000u
#define LINEBUF    64
#define NDEF_MAX    4
#define NDEF_TEXT   1536
#define WRAP        34

static ui_t           *g_ui;
static duneos_input_t  g_in;
static int             g_sw, g_sh;

static nfc_dev_t       s_dev;
static nfc_reader_t    s_rd;
static nfc_emu_t       s_emu;
static pn532_t         s_nfc;
static nfc_ndef_rec_t  s_ndef[NDEF_MAX];
static char            s_ndef_text[NDEF_TEXT];
static volatile int    s_cancel;

static char s_names[MAX_FILES][NFC_NAME_MAX + 1];
static int  s_count;

/* ----- small helpers ------------------------------------------------------- */

static void row(int y, const char *s)
{
    ui_label(g_ui, 4, y, g_sw - 8, s, UI_ALIGN_LEFT, ui_theme(g_ui)->fg, ui_theme(g_ui)->bg);
}

static void row_color(int y, const char *s, uint16_t fg)
{
    ui_label(g_ui, 4, y, g_sw - 8, s, UI_ALIGN_LEFT, fg, ui_theme(g_ui)->bg);
}

static void frame(const char *title, const char *hint)
{
    ui_clear(g_ui);
    ui_titlebar(g_ui, title);
    if (hint) ui_statusbar(g_ui, hint);
}

/* Reads one batch of intents; returns the count, 0 on a timeout, -1 when the
 * input device is gone. A zero `ms` only polls. */
static int next_intents(duneos_intent_t *it, unsigned ms)
{
    int ifd = duneos_input_fd(&g_in);
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(ifd, &rf);
    struct timeval tv = { (time_t)(ms / 1000u), (suseconds_t)(ms % 1000u * 1000u) };
    if (duneos_input_select(ifd + 1, &rf, &tv) <= 0) return 0;
    int n = duneos_input_read(&g_in, it, INPUT_INTENT_BATCH_MAX);
    return n < 0 ? -1 : n;
}

static int back_pending(void)
{
    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    int n = next_intents(it, 0);
    if (n < 0) return 1;
    for (int i = 0; i < n; i++)
        if (it[i].kind == INPUT_INTENT_BACK) return 1;
    return 0;
}

/* Blocks until VALIDATE (returns 1) or BACK or a dead input (returns 0). */
static int wait_validate_or_back(void)
{
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return 0;
        for (int i = 0; i < n; i++) {
            if (it[i].kind == INPUT_INTENT_VALIDATE) return 1;
            if (it[i].kind == INPUT_INTENT_BACK) return 0;
        }
    }
}

static void notice(const char *title, const char *l1, const char *l2)
{
    frame(title, "Back");
    row(24, l1);
    if (l2) row(40, l2);
    ui_flush(g_ui);
    wait_validate_or_back();
}

static void hex_line(char *out, size_t cap, const char *label, const uint8_t *b, size_t n)
{
    static const char H[] = "0123456789ABCDEF";
    size_t k = (size_t)snprintf(out, cap, "%s ", label);
    for (size_t i = 0; i < n && k + 3 < cap; i++) {
        if (i) out[k++] = ':';
        out[k++] = H[b[i] >> 4];
        out[k++] = H[b[i] & 15];
    }
    out[k] = '\0';
}

static const char *type_title(const nfc_dev_t *d, char *buf, size_t cap)
{
    if (nfc_type_is_classic(d->type))
        snprintf(buf, cap, "Mifare Classic %s", nfc_classic_size_name(d->type));
    else
        snprintf(buf, cap, "%s", nfc_type_name(d->type));
    return buf;
}

/* ----- the key dictionary: defaults, then the files on the card --------------- */

static struct {
    int      stage;
    unsigned idx;
    int      fd;
    uint8_t  buf[64];
    int      len, pos;
    char     line[24];
    int      ll;
    int      bad;
} s_ks = { .fd = -1 };

static void ks_close(void)
{
    if (s_ks.fd >= 0) close(s_ks.fd);
    s_ks.fd = -1;
}

static void ks_rewind(void *ctx)
{
    (void)ctx;
    ks_close();
    s_ks.stage = 0;
    s_ks.idx = 0;
    s_ks.len = s_ks.pos = s_ks.ll = s_ks.bad = 0;
}

/* One line done: 1 when it holds a key. */
static int ks_line(uint8_t key[NFC_KEY_LEN])
{
    int ok = 0;
    if (!s_ks.bad) ok = nfc_dict_line(s_ks.line, (size_t)s_ks.ll, key) == 1;
    s_ks.ll = 0;
    s_ks.bad = 0;
    return ok;
}

static int ks_next(void *ctx, uint8_t key[NFC_KEY_LEN])
{
    (void)ctx;
    for (;;) {
        if (s_ks.stage == 0) {
            if (s_ks.idx < NFC_DICT_DEFAULT_COUNT) {
                memcpy(key, nfc_dict_defaults[s_ks.idx++], NFC_KEY_LEN);
                return 1;
            }
            s_ks.stage = 1;
        }
        if (s_ks.stage > 2) return 0;
        if (s_ks.fd < 0) {
            s_ks.fd = open(s_ks.stage == 1 ? DICT_USER_PATH : DICT_SYSTEM_PATH, O_RDONLY);
            s_ks.len = s_ks.pos = s_ks.ll = s_ks.bad = 0;
            if (s_ks.fd < 0) { s_ks.stage++; continue; }
        }
        while (s_ks.pos < s_ks.len) {
            char c = (char)s_ks.buf[s_ks.pos++];
            if (c == '\n') {
                if (ks_line(key)) return 1;
            } else if (s_ks.ll < (int)sizeof(s_ks.line)) {
                s_ks.line[s_ks.ll++] = c;
            } else {
                s_ks.bad = 1;
            }
        }
        ssize_t r = read(s_ks.fd, s_ks.buf, sizeof(s_ks.buf));
        if (r > 0) { s_ks.len = (int)r; s_ks.pos = 0; continue; }
        int got = s_ks.ll > 0 && ks_line(key);
        ks_close();
        s_ks.stage++;
        if (got) return 1;
    }
}

/* ----- saving and loading .nfc files ----------------------------------------- */

static int path_exists(void *ctx, const char *path)
{
    (void)ctx;
    struct stat st;
    if (stat(path, &st) == 0) return 1;
    return errno == ENOENT ? 0 : (errno ? -errno : -EIO);
}

static int path_rename(void *ctx, const char *from, const char *to)
{
    (void)ctx;
    return rename(from, to) == 0 ? 0 : (errno ? -errno : -EIO);
}

static const nfc_names_ops_t NAME_OPS = { path_exists, path_rename, NULL };

static int write_all(int fd, const char *s, size_t n)
{
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w <= 0) return errno ? -errno : -EIO;
        s += w;
        n -= (size_t)w;
    }
    return 0;
}

static int sink(void *ctx, const char *s, size_t n)
{
    return write_all(*(int *)ctx, s, n);
}

static int ensure_dir(const char *path)
{
    if (mkdir(path, 0755) < 0 && errno != EEXIST) return errno ? -errno : -EIO;
    return 0;
}

static int save_file(const nfc_dev_t *d, const char *name)
{
    char path[NFC_PATH_MAX];
    int rc = ensure_dir(NFC_DIR);
    if (rc < 0) return rc;
    rc = nfc_name_path(NFC_DIR, name, path, sizeof(path));
    if (rc < 0) return rc;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (fd < 0) return errno ? -errno : -EIO;
    rc = nfc_file_serialize(d, sink, &fd);
    if (close(fd) < 0 && rc == 0) rc = errno ? -errno : -EIO;
    return rc;
}

static int load_file(const char *name, nfc_dev_t *d)
{
    char path[NFC_PATH_MAX];
    int rc = nfc_name_path(NFC_DIR, name, path, sizeof(path));
    if (rc < 0) return rc;
    int fd = open(path, O_RDONLY);
    if (fd < 0) return errno ? -errno : -EIO;
    nfc_file_parser_t p;
    nfc_file_parser_init(&p, d);
    char chunk[128];
    for (;;) {
        ssize_t r = read(fd, chunk, sizeof(chunk));
        if (r < 0) { rc = errno ? -errno : -EIO; break; }
        if (r == 0) break;
        rc = nfc_file_parser_feed(&p, chunk, (size_t)r);
        if (rc < 0) break;
    }
    close(fd);
    if (rc < 0) return rc;
    return nfc_file_parser_end(&p);
}

/* ----- text entry (the name of a card) ----------------------------------------- */

/* Runs the line editor or on-screen keyboard, prefilled; returns 1 and the
 * text in `buf` on submit, 0 on cancel. */
SCREEN int ask_name(const char *prompt, const char *initial, char *buf, int cap)
{
    ui_text_entry_t te;
    int bar = 8 + 2 * ui_theme(g_ui)->pad;
    int top = bar + 14;
    ui_text_entry_init(&te, 2, top, g_sw - 4, g_sh - top - bar, buf, NULL, cap, prompt,
                       false, duneos_input_has_keyboard(&g_in.topo), ui_vkbd_backend());
    ui_text_entry_prefill(&te, initial);
    for (;;) {
        frame("name", NULL);
        ui_text_entry_draw(g_ui, &te);
        ui_flush(g_ui);
        int redraw = 0;
        while (!redraw) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = next_intents(it, 1000);
            if (n < 0) return 0;
            for (int i = 0; i < n; i++) {
                switch (ui_text_entry_intent(&te, &it[i])) {
                case UI_TEXT_ENTRY_SUBMIT: return 1;
                case UI_TEXT_ENTRY_CANCEL: return 0;
                case UI_TEXT_ENTRY_CHANGED: redraw = 1; break;
                default: break;
                }
            }
        }
    }
}

/* ----- the read screen ---------------------------------------------------------- */

typedef struct {
    int stage;
    int out;
    int slices;
} poller_t;

static int poller_step(poller_t *p, pn532_target_t *t)
{
    static const uint8_t brty[3] = { PN532_BRTY_106A, PN532_BRTY_212F, PN532_BRTY_106B };
    static const uint8_t felica[] = { 0x00, 0xFF, 0xFF, 0x01, 0x00 };
    static const uint8_t typeb[]  = { 0x00 };
    static const int limit[3] = { A_SLICES, OTHER_SLICES, OTHER_SLICES };

    if (!p->out) {
        const uint8_t *init = p->stage == 1 ? felica : p->stage == 2 ? typeb : NULL;
        size_t n = p->stage == 1 ? sizeof(felica) : p->stage == 2 ? sizeof(typeb) : 0;
        int rc = pn532_list_start_ex(&s_nfc, brty[p->stage], init, n);
        if (rc < 0) { pn532_abort(&s_nfc); return rc; }
        p->out = 1;
        p->slices = 0;
    }
    int rc = pn532_list_poll_ex(&s_nfc, brty[p->stage], t, POLL_SLICE_MS);
    if (rc == -ETIMEDOUT) {
        if (++p->slices >= limit[p->stage]) {
            pn532_abort(&s_nfc);
            p->out = 0;
            p->stage = (p->stage + 1) % 3;
            usleep(PAUSE_US);
        }
        return 0;
    }
    p->out = 0;
    if (rc == 1) return 1;
    p->stage = (p->stage + 1) % 3;
    return rc < 0 && rc != -EBADMSG ? rc : 0;
}

/* Brings the chip up. Returns 0, or draws why not and returns -errno. */
SCREEN int chip_up(void)
{
    const pn532_cfg_t cfg = {
        .i2c_dev   = DUNEOS_NFC_I2C_DEV,
        .addr      = DUNEOS_NFC_ADDR,
        .reset_pin = NFC_RESET_PIN,
    };
    char line[LINEBUF];
    pn532_fw_t fw;
    int rc = pn532_open(&s_nfc, &cfg);
    if (rc < 0) {
        snprintf(line, sizeof(line), "open %s: %d", DUNEOS_NFC_I2C_DEV, rc);
        notice("nfc", line, NULL);
        return rc;
    }
    if ((rc = pn532_wake(&s_nfc)) < 0 || (rc = pn532_get_firmware(&s_nfc, &fw)) < 0) {
        snprintf(line, sizeof(line), "PN532 no answer (%d)", rc);
        notice("nfc", line, NULL);
        pn532_close(&s_nfc);
        return rc;
    }
    if (fw.ic != PN532_IC_PN532) {
        snprintf(line, sizeof(line), "PN532 IC 0x%02X, not 0x%02X", fw.ic, PN532_IC_PN532);
        notice("nfc", line, NULL);
        pn532_close(&s_nfc);
        return -ENODEV;
    }
    return 0;
}

static void draw_progress(unsigned done, unsigned total, int key_b)
{
    char line[LINEBUF], title[LINEBUF];
    frame("reading", "Back: stop");
    row(18, type_title(&s_dev, title, sizeof(title)));
    hex_line(line, sizeof(line), "UID", s_dev.uid, s_dev.uid_len);
    row(30, line);
    if (nfc_type_is_classic(s_dev.type)) {
        snprintf(line, sizeof(line), "sectors %u/%u  keys found %u", done, total, s_rd.found_n);
        row(46, line);
        snprintf(line, sizeof(line), "sector %d  key %c", s_rd.sector, key_b ? 'B' : 'A');
        row(58, line);
    } else if (nfc_type_is_ul(s_dev.type)) {
        snprintf(line, sizeof(line), "pages %u/%u", done, total);
        row(46, line);
    } else {
        row(46, "reading...");
    }
    ui_flush(g_ui);
}

/* Steps the reader to its end. Returns 1 when finished, 0 when BACK stopped it,
 * -errno when the chip stopped answering (the model is still usable). */
SCREEN int read_card(const pn532_target_t *t)
{
    nfc_read_cfg_t cfg = { .keys = { ks_rewind, ks_next, NULL }, .cancel = &s_cancel };
    s_cancel = 0;
    ks_rewind(NULL);
    int rc = nfc_read_init(&s_rd, &s_nfc, &s_dev, t, &cfg);
    if (rc < 0) return rc;

    unsigned shown_done = (unsigned)-1, shown_sector = (unsigned)-1;
    int shown_b = -1;
    for (;;) {
        unsigned done, total;
        nfc_read_progress(&s_rd, &done, &total);
        if (done != shown_done || (unsigned)s_rd.sector != shown_sector || s_rd.key_b != shown_b) {
            shown_done = done;
            shown_sector = (unsigned)s_rd.sector;
            shown_b = s_rd.key_b;
            draw_progress(done, total, s_rd.key_b);
        }
        if (back_pending()) s_cancel = 1;
        rc = nfc_read_step(&s_rd);
        if (rc == NFC_READ_MORE) continue;
        ks_close();
        if (rc < 0) return rc;
        return s_rd.cancelled ? 0 : 1;
    }
}

static void ndef_summary(char *out, size_t cap)
{
    out[0] = '\0';
    int n = nfc_ndef_from_dev(&s_dev, s_ndef, NDEF_MAX);
    if (n <= 0) return;
    const nfc_ndef_rec_t *r = &s_ndef[0];
    switch (r->kind) {
    case NFC_NDEF_URI:  snprintf(out, cap, "URI %s", r->text); break;
    case NFC_NDEF_TEXT: snprintf(out, cap, "Text %s", r->text); break;
    case NFC_NDEF_WIFI: snprintf(out, cap, "Wi-Fi %s", r->ssid); break;
    default:            snprintf(out, cap, "NDEF %s", r->type); break;
    }
}

/* The numbers the result and the info screens share. */
static int summary_rows(int y0, int partial)
{
    char line[LINEBUF], title[LINEBUF];
    int y = y0;
    row_color(y, type_title(&s_dev, title, sizeof(title)), ui_theme(g_ui)->accent);
    y += 12;
    hex_line(line, sizeof(line), "UID", s_dev.uid, s_dev.uid_len);
    row(y, line);
    y += 12;
    snprintf(line, sizeof(line), "ATQA %04X  SAK %02X", s_dev.atqa, s_dev.sak);
    row(y, line);
    y += 12;
    if (s_dev.ats_len) {
        hex_line(line, sizeof(line), "ATS", s_dev.ats, s_dev.ats_len < 8 ? s_dev.ats_len : 8);
        row(y, line);
        y += 12;
    }
    if (nfc_type_is_ul(s_dev.type)) {
        snprintf(line, sizeof(line), "pages %u/%u", s_dev.u.ul.pages_read, s_dev.u.ul.pages_total);
        row(y, line);
        y += 12;
        if (partial) {
            snprintf(line, sizeof(line), "partial: %u/%u", s_dev.u.ul.pages_read,
                     s_dev.u.ul.pages_total);
            row_color(y, line, GFX_RGB(240, 90, 90));
            y += 12;
        }
    } else if (nfc_type_is_classic(s_dev.type)) {
        int nb = nfc_classic_blocks(s_dev.type), known = 0;
        for (int b = 0; b < nb; b++) known += nfc_classic_block_known(&s_dev, b);
        snprintf(line, sizeof(line), "blocks %d/%d known", known, nb);
        row(y, line);
        y += 12;
        if (partial || known < nb) {
            snprintf(line, sizeof(line), "partial: %d/%d", known, nb);
            row_color(y, line, GFX_RGB(240, 90, 90));
            y += 12;
        }
    }
    ndef_summary(line, sizeof(line));
    if (line[0]) {
        row(y, line);
        y += 12;
    }
    return y;
}

SCREEN void save_flow(void)
{
    char base[NFC_NAME_MAX + 1], name[NFC_NAME_MAX + 1], entered[NFC_NAME_MAX + 1];
    if (nfc_name_default(&s_dev, base, sizeof(base)) < 0 ||
        nfc_name_unique(&NAME_OPS, NFC_DIR, base, name, sizeof(name)) < 0) {
        notice("save", "no usable name", NULL);
        return;
    }
    if (!ask_name("name ", name, entered, sizeof(entered))) return;
    int rc = nfc_name_unique(&NAME_OPS, NFC_DIR, entered, name, sizeof(name));
    if (rc < 0) { notice("save", "name not usable", NULL); return; }
    rc = save_file(&s_dev, name);
    char line[LINEBUF];
    if (rc == 0) snprintf(line, sizeof(line), "saved %s.nfc", name);
    else snprintf(line, sizeof(line), "save failed: %d", rc);
    notice("save", line, rc == 0 ? NFC_DIR : NULL);
}

SCREEN void result_screen(int partial)
{
    for (;;) {
        frame("card", "OK: save   Back");
        summary_rows(18, partial);
        ui_flush(g_ui);
        if (!wait_validate_or_back()) return;
        save_flow();
    }
}

SCREEN void other_screen(const pn532_target_t *t)
{
    char line[LINEBUF];
    frame("card", "Back");
    if (t->kind == PN532_TARGET_FELICA) {
        row(18, "FeliCa");
        hex_line(line, sizeof(line), "IDm", t->uid, 8);
        row(30, line);
        hex_line(line, sizeof(line), "PMm", t->pmm, 8);
        row(42, line);
    } else {
        row(18, "ISO14443-3B");
        hex_line(line, sizeof(line), "PUPI", t->uid, t->uid_len);
        row(30, line);
    }
    row_color(60, "save not supported for this type", GFX_RGB(240, 90, 90));
    ui_flush(g_ui);
    wait_validate_or_back();
}

SCREEN void screen_read(void)
{
    if (chip_up() < 0) return;
    poller_t p = { 0 };
    int shown = 0;
    for (;;) {
        if (!shown) {
            frame("read", "Back");
            row(24, "Hold a card on the reader");
            ui_flush(g_ui);
            shown = 1;
        }
        pn532_target_t t;
        int rc = poller_step(&p, &t);
        if (rc < 0) {
            char line[LINEBUF];
            snprintf(line, sizeof(line), "PN532 error %d", rc);
            notice("read", line, NULL);
            break;
        }
        if (rc == 1) {
            shown = 0;
            p.out = 0;
            if (t.kind != PN532_TARGET_A) {
                other_screen(&t);
            } else {
                frame("reading", "Back: stop");
                row(24, "reading...");
                ui_flush(g_ui);
                int rr = read_card(&t);
                if (rr < 0) {
                    char line[LINEBUF];
                    snprintf(line, sizeof(line), "read stopped: %d", rr);
                    notice("read", line, "partial result kept");
                    result_screen(1);
                } else if (rr == 1) {
                    result_screen(nfc_read_is_partial(&s_rd));
                } else {
                    break;
                }
            }
            pn532_release(&s_nfc, 0);
            continue;
        }
        if (back_pending()) break;
    }
    if (p.out) pn532_abort(&s_nfc);
    pn532_close(&s_nfc);
}

/* ----- the saved list ----------------------------------------------------------- */

static void scan_saved(void)
{
    s_count = 0;
    DIR *d = opendir(NFC_DIR);
    if (!d) return;
    struct dirent *e;
    while (s_count < MAX_FILES && (e = readdir(d)) != NULL) {
        if (!nfc_file_is_name(e->d_name)) continue;
        size_t n = strlen(e->d_name) - 4;
        if (n > NFC_NAME_MAX) continue;
        int at = s_count++;
        while (at > 0 && strcasecmp(s_names[at - 1], e->d_name) > 0) {
            memcpy(s_names[at], s_names[at - 1], sizeof(s_names[0]));
            at--;
        }
        memcpy(s_names[at], e->d_name, n);
        s_names[at][n] = '\0';
    }
    closedir(d);
}

static void ndef_append(size_t *k, const char *label, const char *s)
{
    size_t ll = strlen(label);
    size_t sl = strlen(s);
    size_t at = 0;
    do {
        size_t take = sl - at > WRAP - ll ? WRAP - ll : sl - at;
        int w = snprintf(s_ndef_text + *k, NDEF_TEXT - *k, "%s%.*s\n",
                         at == 0 ? label : "", (int)take, s + at);
        if (w < 0 || (size_t)w >= NDEF_TEXT - *k) return;
        *k += (size_t)w;
        at += take;
        ll = 0;
    } while (at < sl);
}

SCREEN void ndef_screen(int count)
{
    size_t k = 0;
    s_ndef_text[0] = '\0';
    for (int i = 0; i < count; i++) {
        const nfc_ndef_rec_t *r = &s_ndef[i];
        switch (r->kind) {
        case NFC_NDEF_URI:
            ndef_append(&k, "URI ", r->text);
            break;
        case NFC_NDEF_TEXT:
            ndef_append(&k, "Text ", r->text);
            if (r->lang[0]) ndef_append(&k, "lang ", r->lang);
            break;
        case NFC_NDEF_WIFI:
            ndef_append(&k, "SSID ", r->ssid);
            ndef_append(&k, "Auth ", r->auth);
            ndef_append(&k, "Key ", r->net_key);
            break;
        default: {
            char b[LINEBUF];
            snprintf(b, sizeof(b), "%s, %u bytes", r->type, (unsigned)r->payload_len);
            ndef_append(&k, "Record ", b);
            break;
        }
        }
    }
    int bar = 8 + 2 * ui_theme(g_ui)->pad;
    ui_pager_t pg;
    ui_pager_init(&pg, 0, bar, g_sw, g_sh - 2 * bar);
    ui_pager_set(&pg, s_ndef_text, (int)k);
    frame("ndef", "Up/Down: scroll   Back");
    ui_pager_draw(g_ui, &pg);
    ui_flush(g_ui);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return;
        for (int i = 0; i < n; i++) {
            if (it[i].kind == INPUT_INTENT_BACK) {
                memset(s_ndef_text, 0, sizeof(s_ndef_text));
                return;
            }
            if (ui_pager_intent(&pg, &it[i])) {
                ui_pager_draw(g_ui, &pg);
                ui_flush(g_ui);
            }
        }
    }
}

enum { ACT_NDEF = 1, ACT_RENAME, ACT_DELETE };

/* Returns 1 when the file list changed (renamed or deleted). */
SCREEN int info_screen(const char *name)
{
    char line[LINEBUF];
    int rc = load_file(name, &s_dev);
    int ndef = 0;
    frame(name, "OK: actions   Back");
    if (rc < 0) {
        snprintf(line, sizeof(line), "unreadable (%d)", rc);
        row(24, line);
    } else {
        summary_rows(18, 0);
        ndef = nfc_ndef_from_dev(&s_dev, s_ndef, NDEF_MAX);
        if (ndef < 0) ndef = 0;
    }
    ui_flush(g_ui);

    for (;;) {
        if (!wait_validate_or_back()) return 0;
        ui_action_t acts[3];
        int n = 0;
        if (ndef > 0) acts[n++] = (ui_action_t){ ACT_NDEF, "NDEF" };
        acts[n++] = (ui_action_t){ ACT_RENAME, "Rename" };
        acts[n++] = (ui_action_t){ ACT_DELETE, "Delete" };
        ui_action_menu_t m;
        ui_action_menu_init(&m, g_sw / 4, 20, g_sw / 2, 12 * (n + 1) + 8, "Actions", acts, n);
        ui_action_menu_draw(g_ui, &m);
        ui_flush(g_ui);

        int chosen = UI_ACTION_MENU_NONE;
        while (chosen == UI_ACTION_MENU_NONE || chosen == UI_ACTION_MENU_MOVED) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int cnt = next_intents(it, 1000);
            if (cnt < 0) return 0;
            for (int i = 0; i < cnt; i++) {
                int r = ui_action_menu_intent(&m, &it[i]);
                if (r == UI_ACTION_MENU_MOVED) {
                    ui_action_menu_draw(g_ui, &m);
                    ui_flush(g_ui);
                } else if (r != UI_ACTION_MENU_NONE) {
                    chosen = r;
                }
            }
        }

        if (chosen == ACT_NDEF) {
            ndef_screen(ndef);
        } else if (chosen == ACT_RENAME) {
            char entered[NFC_NAME_MAX + 1];
            if (ask_name("name ", name, entered, sizeof(entered))) {
                int rr = nfc_name_rename(&NAME_OPS, NFC_DIR, name, entered);
                if (rr == 0) return 1;
                notice("rename", rr == -EEXIST ? "that name is taken" : "rename failed", NULL);
            }
        } else if (chosen == ACT_DELETE) {
            frame("delete", "OK: delete   Back: keep");
            row(24, name);
            row(40, "Delete this card?");
            ui_flush(g_ui);
            if (wait_validate_or_back()) {
                char path[NFC_PATH_MAX];
                if (nfc_name_path(NFC_DIR, name, path, sizeof(path)) == 0 && unlink(path) == 0)
                    return 1;
                notice("delete", "delete failed", NULL);
            }
        }
        rc = load_file(name, &s_dev);
        frame(name, "OK: actions   Back");
        if (rc == 0) summary_rows(18, 0);
        ui_flush(g_ui);
    }
}

/* Lists /sd/nfc. Returns 1 with the chosen name in `out`, 0 on BACK or a dead
 * input. */
SCREEN int pick_saved(const char *title, char *out, size_t cap)
{
    const char *items[MAX_FILES];
    ui_list_t list;
    int bar = 8 + 2 * ui_theme(g_ui)->pad;
    ui_list_init(&list, 0, bar + 2, g_sw, g_sh - 2 * bar - 2);
    scan_saved();
    for (int i = 0; i < s_count; i++) items[i] = s_names[i];
    ui_list_set_items(&list, items, s_count);
    frame(title, "OK: choose   Back");
    if (s_count == 0) row(24, "no saved cards in /sd/nfc");
    else ui_list_draw(g_ui, &list);
    ui_flush(g_ui);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return 0;
        for (int i = 0; i < n; i++) {
            ui_list_event_t ev = s_count ? ui_list_intent(&list, &it[i]) : UI_LIST_NONE;
            if (it[i].kind == INPUT_INTENT_BACK || ev == UI_LIST_CANCEL) return 0;
            if (ev == UI_LIST_MOVED) {
                ui_list_draw(g_ui, &list);
                ui_flush(g_ui);
            } else if (ev == UI_LIST_SELECT) {
                snprintf(out, cap, "%s", s_names[list.sel]);
                return 1;
            }
        }
    }
}

SCREEN void screen_saved(void)
{
    char name[NFC_NAME_MAX + 1];
    while (pick_saved("saved", name, sizeof(name))) info_screen(name);
}

/* ----- write to a magic card ---------------------------------------------------- */

enum { KIND_GEN1A, KIND_GEN2, KIND_COUNT };

/* Returns the kind chosen, or -1 on BACK. */
SCREEN int pick_kind(void)
{
    static const char *const items[KIND_COUNT] = {
        "Gen1a (UID backdoor)", "Gen2 / CUID (block 0)"
    };
    ui_list_t list;
    int bar = 8 + 2 * ui_theme(g_ui)->pad;
    ui_list_init(&list, 0, bar + 2, g_sw, g_sh - 2 * bar - 2);
    ui_list_set_items(&list, items, KIND_COUNT);
    frame("magic card type", "OK: choose   Back");
    ui_list_draw(g_ui, &list);
    ui_flush(g_ui);
    for (;;) {
        duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
        int n = next_intents(it, 1000);
        if (n < 0) return -1;
        for (int i = 0; i < n; i++) {
            ui_list_event_t ev = ui_list_intent(&list, &it[i]);
            if (ev == UI_LIST_CANCEL) return -1;
            if (ev == UI_LIST_MOVED) {
                ui_list_draw(g_ui, &list);
                ui_flush(g_ui);
            } else if (ev == UI_LIST_SELECT) {
                return list.sel;
            }
        }
    }
}

/* Polls for a type A card until one answers. Returns 1 with it in *t, 0 on
 * BACK, -errno when the chip fails. */
SCREEN int wait_card_a(pn532_target_t *t)
{
    int out = 0;
    for (;;) {
        if (!out) {
            int rc = pn532_list_start(&s_nfc);
            if (rc < 0) return rc;
            out = 1;
        }
        int rc = pn532_list_poll(&s_nfc, t, POLL_SLICE_MS);
        if (rc == -ETIMEDOUT) {
            if (back_pending()) { pn532_abort(&s_nfc); return 0; }
            continue;
        }
        out = 0;
        if (rc == 1) return 1;
        if (rc < 0 && rc != -EBADMSG) return rc;
        usleep(PAUSE_US);
    }
}

static void write_progress(void *ctx, unsigned done, unsigned total)
{
    (void)ctx;
    char line[LINEBUF];
    frame("writing", "Back: stop");
    snprintf(line, sizeof(line), "block %u/%u", done, total);
    row(24, line);
    ui_flush(g_ui);
    if (back_pending()) s_cancel = 1;
}

SCREEN void write_result(int rc)
{
    char line[LINEBUF];
    if (rc == 0) {
        notice("write", "card written", "read it back to compare");
    } else if (rc == -ENOTSUP) {
        notice("write", "no Gen1a backdoor on this card", "nothing was written");
    } else if (rc == -ECANCELED) {
        notice("write", "stopped", "the card is half written");
    } else if (rc == -EACCES) {
        notice("write", "no key opens a sector", "the card is half written");
    } else if (rc == -EIO) {
        notice("write", "the card refused a write", "the card may be half written");
    } else if (rc == -EINVAL) {
        notice("write", "this card or dump cannot be written", "nothing was written");
    } else {
        snprintf(line, sizeof(line), "write failed: %d", rc);
        notice("write", line, "the card may be half written");
    }
}

SCREEN void screen_write(void)
{
    char name[NFC_NAME_MAX + 1];
    if (!pick_saved("write: choose dump", name, sizeof(name))) return;
    int rc = load_file(name, &s_dev);
    if (rc < 0) { notice("write", "file unreadable", NULL); return; }
    if (!nfc_type_is_classic(s_dev.type)) {
        notice("write", "not a MIFARE Classic dump", "only Classic is cloned");
        return;
    }
    if (nfc_write_check(&s_dev) < 0) {
        int nb = nfc_classic_blocks(s_dev.type), unknown = 0;
        for (int b = 0; b < nb; b++) unknown += !nfc_classic_block_known(&s_dev, b);
        notice("write", unknown ? "dump has unknown bytes in it" : "bad block 0 or access bits",
               "refused: it could brick the card");
        return;
    }
    int kind = pick_kind();
    if (kind < 0 || chip_up() < 0) return;

    frame("write", "Back");
    row(24, "Hold the blank magic card");
    ui_flush(g_ui);
    pn532_target_t t;
    rc = wait_card_a(&t);
    if (rc != 1) {
        if (rc < 0) {
            char line[LINEBUF];
            snprintf(line, sizeof(line), "PN532 error %d", rc);
            notice("write", line, NULL);
        }
        pn532_close(&s_nfc);
        return;
    }

    char line[LINEBUF];
    frame("write", "OK: write   Back: cancel");
    row(18, name);
    hex_line(line, sizeof(line), "from", s_dev.uid, s_dev.uid_len);
    row(30, line);
    hex_line(line, sizeof(line), "to", t.uid, t.uid_len);
    row(42, line);
    row_color(54, kind == KIND_GEN1A ? "Gen1a: overwrites every block" : "Gen2: overwrites every block",
              GFX_RGB(240, 90, 90));
    row_color(66, "block 0 and all keys change", GFX_RGB(240, 90, 90));
    ui_flush(g_ui);
    if (wait_validate_or_back()) {
        nfc_write_cfg_t cfg = { write_progress, NULL, &s_cancel };
        s_cancel = 0;
        rc = kind == KIND_GEN1A ? nfc_write_gen1a(&s_nfc, &s_dev, &t, &cfg)
                                : nfc_write_gen2(&s_nfc, &s_dev, &t, &cfg);
        pn532_release(&s_nfc, 0);
        write_result(rc);
    } else {
        pn532_release(&s_nfc, 0);
    }
    pn532_close(&s_nfc);
}

/* ----- emulate an NDEF tag -------------------------------------------------------- */

static void draw_emulating(const char *name, uint32_t apdus)
{
    char line[LINEBUF];
    frame("emulating", "Back: stop");
    row(18, name);
    ndef_summary(line, sizeof(line));
    if (line[0]) row(30, line);
    row(46, "Hold a phone on the reader");
    snprintf(line, sizeof(line), "requests answered %u", (unsigned)apdus);
    row(58, line);
    ui_flush(g_ui);
}

SCREEN void screen_emulate(void)
{
    char name[NFC_NAME_MAX + 1];
    if (!pick_saved("emulate: choose file", name, sizeof(name))) return;
    int rc = load_file(name, &s_dev);
    if (rc < 0) { notice("emulate", "file unreadable", NULL); return; }
    if (nfc_type_is_classic(s_dev.type)) {
        notice("emulate", "emulation not supported", "by the PN532");
        return;
    }
    if (chip_up() < 0) return;
    uint8_t uid3[3] = { 0, 0, 0 };
    for (int i = 0; i < 3 && i < s_dev.uid_len; i++) uid3[i] = s_dev.uid[s_dev.uid_len - 1 - i];
    s_cancel = 0;
    rc = nfc_emu_init(&s_emu, &s_nfc, &s_dev, uid3, &s_cancel);
    if (rc < 0) {
        notice("emulate", rc == -ENOTSUP ? "no NDEF message in this file" : "NDEF data is damaged",
               NULL);
        pn532_close(&s_nfc);
        return;
    }
    uint32_t shown = (uint32_t)-1;
    for (;;) {
        if (s_emu.apdus != shown) {
            shown = s_emu.apdus;
            draw_emulating(name, shown);
        }
        if (back_pending()) s_cancel = 1;
        rc = nfc_emu_step(&s_emu);
        if (rc == NFC_EMU_MORE) continue;
        if (rc < 0) {
            char line[LINEBUF];
            snprintf(line, sizeof(line), "PN532 error %d", rc);
            notice("emulate", line, NULL);
        }
        break;
    }
    pn532_close(&s_nfc);
}

/* ----- main menu ------------------------------------------------------------------ */

enum { MENU_READ, MENU_SAVED, MENU_WRITE, MENU_EMULATE, MENU_COUNT };

SCREEN void main_menu(void)
{
    static const char *const items[MENU_COUNT] = {
        "Read", "Saved", "Write to magic card", "Emulate NDEF"
    };
    ui_list_t list;
    int bar = 8 + 2 * ui_theme(g_ui)->pad;
    ui_list_init(&list, 0, bar + 2, g_sw, g_sh - 2 * bar - 2);
    ui_list_set_items(&list, items, MENU_COUNT);
    for (;;) {
        frame("nfc", "OK: open   Back: exit");
        ui_list_draw(g_ui, &list);
        ui_flush(g_ui);
        int redraw = 0;
        while (!redraw) {
            duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
            int n = next_intents(it, 1000);
            if (n < 0) return;
            for (int i = 0; i < n; i++) {
                ui_list_event_t ev = ui_list_intent(&list, &it[i]);
                if (ev == UI_LIST_CANCEL) return;
                if (ev == UI_LIST_MOVED) {
                    ui_list_draw(g_ui, &list);
                    ui_flush(g_ui);
                } else if (ev == UI_LIST_SELECT) {
                    if (list.sel == MENU_READ) screen_read();
                    else if (list.sel == MENU_SAVED) screen_saved();
                    else if (list.sel == MENU_WRITE) screen_write();
                    else screen_emulate();
                    redraw = 1;
                    break;
                }
            }
        }
    }
}

static void probe_say(void *ctx, const char *line)
{
    (void)ctx;
    char out[NFC_PROBE_LINE_MAX + 1];
    int n = snprintf(out, sizeof(out), "%s\n", line);
    if (n > 0) write(STDOUT_FILENO, out, (size_t)n);
}

__attribute__((noinline)) static int run_probe(void)
{
    const pn532_cfg_t cfg = {
        .i2c_dev   = DUNEOS_NFC_I2C_DEV,
        .addr      = DUNEOS_NFC_ADDR,
        .reset_pin = NFC_RESET_PIN,
    };
    int rc = pn532_open(&s_nfc, &cfg);
    if (rc < 0) {
        char line[NFC_PROBE_LINE_MAX];
        snprintf(line, sizeof(line), "PN532 no answer (%d)", rc);
        probe_say(NULL, line);
        return 1;
    }
    rc = nfc_probe(&s_nfc, probe_say, NULL);
    pn532_close(&s_nfc);
    return rc < 0;
}

__attribute__((noinline)) static int wants_probe(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, 4);
    return argc >= 2 && strcmp(argv[1], "probe") == 0;
}

void app_main(void)
{
    if (wants_probe()) duneos_exit(run_probe());

    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);
    if (duneos_input_open(&g_in) != 0) { gfx_close(g); duneos_exit(11); }
    g_ui = ui_create(g);
    if (!g_ui) { duneos_input_close(&g_in); gfx_close(g); duneos_exit(12); }
    uint16_t w, h;
    ui_size(g_ui, &w, &h);
    g_sw = w;
    g_sh = h;

    main_menu();

    ui_destroy(g_ui);
    duneos_input_close(&g_in);
    gfx_close(g);
    duneos_exit(0);
}
