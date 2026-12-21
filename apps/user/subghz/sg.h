#pragma once

/*
 * subghz — the shared declarations of the Sub-GHz app's units: the radio
 * (sg_radio.c), the files (sg_files.c), the headless board checks (sg_tests.c),
 * the screens (sg_screens.c) and app_main (sg_main.c).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "duneos/board.h"
#include "duneos/cc1101.h"
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "duneos/sub_capture.h"
#include "duneos/sub_file.h"
#include "duneos/sub_names.h"
#include "duneos/sub_proto.h"
#include "duneos/sub_rolling.h"
#include "duneos/ui.h"

extern void duneos_exit(int code);
/* XSI-obsolescent, hidden by PicoLibc's headers; the kernel exports it. */
extern int usleep(unsigned int useconds);

#ifndef DUNEOS_RADIO_SPI_DEV
#error "subghz needs the radio capability on a board with a raw-SPI radio"
#endif

#ifndef DUNEOS_RADIO_RX_DEV
#error "subghz records on the node of a board that wires the radio's GDO2 pin"
#endif

#ifndef DUNEOS_SUBGHZ_DIR
#define DUNEOS_SUBGHZ_DIR "/sd/subghz"
#endif

/* Each screen keeps its own frame: inlined into app_main they would add up. */
#define SCREEN __attribute__((noinline))

#define MAX_FILES       128
#define FILE_LEN        64
#define PATH_LEN        (FILE_LEN + 32)
#define SUB_MAX_SAMPLES SUB_CAPTURE_MAX_SAMPLES

#define DRAIN_WORDS     128
#define GATE_OUT_WORDS  (DRAIN_WORDS + SUB_GATE_HIST + 2)
#define POLL_SLICE_MS   20
#define US_PER_MS       1000
#define US_PER_S        1000000

/* Everything big lives on the heap: the 64 KiB sample array and the file list
 * would not fit the app's data pool. */
typedef struct {
    int32_t samples[SUB_MAX_SAMPLES];
    char    files[MAX_FILES][FILE_LEN];
} bufs_t;

extern bufs_t *g_b;
extern int     g_nfiles;

/* ----- settings (Settings screen) -------------------------------------------- */

typedef enum { TXP_PRESET = 0, TXP_LOW, TXP_LOWEST, TXP_COUNT } txp_t;

typedef struct {
    txp_t        tx_power;
    sub_preset_t preset;
} settings_t;

extern settings_t g_set;

#define PRESET_DEFAULT SUB_PRESET_OOK_650
#define FREQ_DEFAULT_HZ 433920000u

/* The PATABLE byte of a power choice at a frequency; 0 keeps the preset's own. */
uint8_t sg_power_byte(txp_t choice, uint32_t hz);
const char *sg_power_label(txp_t choice);

/* ----- radio (sg_radio.c) ---------------------------------------------------- */

void sg_say(const char *fmt, ...);
int  sg_neg_errno(void);
bool sg_in_chip_band(uint32_t hz);
void sg_fill_cfg(cc1101_cfg_t *cfg);
int  sg_band_switch(uint32_t hz, int *sw1, int *sw2);

/* Keys the first `n` samples of g_b out once on m's frequency and modulation.
 * Returns 0 or a negative errno; *stage names the step that failed. Nothing is
 * sent when the frequency is outside the chip's bands (-EINVAL). *sent_us
 * (optional) gets the time the write() took. */
int sg_transmit(const sub_meta_t *m, size_t n, uint8_t power, const char **stage,
                uint32_t *sent_us);

typedef struct {
    cc1101_t   radio;
    int        fd;
    uint32_t   hz;
    sub_cap_t  cap;
    sub_gate_t gate;
    bool       gated;
    unsigned   ring_overflows;
    unsigned   words;
    int        rssi_dbm;
} rx_t;

int  rx_begin(rx_t *rx, uint32_t hz, sub_preset_t preset, const char **stage);
void rx_end(rx_t *rx);
int  rx_retune(rx_t *rx, uint32_t hz);
bool rx_poll_rssi(rx_t *rx);
void rx_drain(rx_t *rx);
uint32_t sg_now_us(void);
uint32_t sg_now_ms(void);

/* ----- files (sg_files.c) ---------------------------------------------------- */

int  sg_make_dir(void);

/* Reads `path` through the chunked parser into g_b->samples. */
int  sg_read_path(const char *path, sub_meta_t *m, size_t *n);
int  sg_read_file(const char *file, sub_meta_t *m, size_t *n);

/* Writes meta and the first n samples of g_b to `path`. */
int  sg_save_path(const char *path, const sub_meta_t *m, size_t n);

/* "<dir>/<file>" for a file name of the list. */
void sg_file_path(const char *file, char *out, size_t cap);

/* sub_names callback: 1 when "<dir>/<name>.sub" (any case) exists. */
int  sg_name_taken(void *ctx, const char *name);

/* Lists the .sub files of the directory, sorted without regard to case. */
int  sg_scan(void);

/* The list entry without its extension. */
void sg_display_name(const char *file, char *out, size_t cap);

/* Saves under "<dir>/<name>.sub", refusing a name in use (-EEXIST). */
int  sg_save_named(const char *name, const sub_meta_t *m, size_t n);

/* ----- headless checks and screens ------------------------------------------- */

int sg_selftest(void);
int sg_noisetest(void);
int sg_txtest(void);

void sg_ui_run(ui_t *ui, duneos_input_t *in, gfx_ctx_t *gfx);
