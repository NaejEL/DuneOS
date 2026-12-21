/*
 * subghz — the Sub-GHz app: a CC1101 transceiver front end in the manner of
 * Flipper Zero's Sub-GHz app (Read, Read RAW, Saved, Frequency Analyzer,
 * Spectrum, Add Manually, Settings). See sg_screens.c.
 *
 * `run subghz selftest | noisetest | txtest` are the headless board checks
 * (sg_tests.c): GDO2 driven through the chip and recorded, ten seconds of
 * receive in noise, and a timed transmission.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <duneos/bin_args.h>
#include "duneos/gfx.h"
#include "duneos/input.h"
#include "sg.h"

#define SELFTEST_ARG   "selftest"
#define NOISETEST_ARG  "noisetest"
#define TXTEST_ARG     "txtest"
#define ARGV_MAX       4

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[ARGV_MAX];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, ARGV_MAX);
    (void)cwd;

    g_b = malloc(sizeof(*g_b));
    if (!g_b) duneos_exit(13);

    if (argc > 1 && strcmp(argv[1], SELFTEST_ARG) == 0) duneos_exit(sg_selftest());
    if (argc > 1 && strcmp(argv[1], NOISETEST_ARG) == 0) duneos_exit(sg_noisetest());
    if (argc > 1 && strcmp(argv[1], TXTEST_ARG) == 0) duneos_exit(sg_txtest());

    gfx_ctx_t *g = gfx_open_mode(GFX_MODE_STREAM);
    if (!g) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(g); duneos_exit(11); }

    ui_t *ui = ui_create(g);
    if (!ui) { duneos_input_close(&in); gfx_close(g); duneos_exit(12); }

    sg_ui_run(ui, &in, g);

    ui_destroy(ui);
    duneos_input_close(&in);
    gfx_close(g);
    duneos_exit(0);
}
