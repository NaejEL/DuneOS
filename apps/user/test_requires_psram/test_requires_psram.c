/*
 * test_requires_psram — REQ-01's hardware probe. It needs nothing it declares:
 * `requires: {psram: true}` exists only so the launcher has something to warn
 * about on a board without PSRAM (ADR 045). Shows one line, exits on any intent.
 */

#include "duneos/gfx.h"
#include "duneos/ui.h"
#include "duneos/input.h"

extern void duneos_exit(int code);

void app_main(void)
{
    gfx_ctx_t *gfx = gfx_open_mode(GFX_MODE_STREAM);
    if (!gfx) duneos_exit(10);

    duneos_input_t in;
    if (duneos_input_open(&in) != 0) { gfx_close(gfx); duneos_exit(11); }

    ui_t *ui = ui_create(gfx);
    if (!ui) { duneos_input_close(&in); gfx_close(gfx); duneos_exit(10); }

    ui_message(ui, "requires: psram", "Running.\nAny key exits.");
    ui_flush(ui);

    duneos_intent_t it[INPUT_INTENT_BATCH_MAX];
    while (duneos_input_read(&in, it, INPUT_INTENT_BATCH_MAX) <= 0) {
    }

    ui_destroy(ui);
    duneos_input_close(&in);
    gfx_close(gfx);
    duneos_exit(0);
}
