/*
 * libgame — see <duneos/game.h>.
 */

#include "duneos/game.h"

#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <sys/select.h>
#include <sys/time.h>

int game_open(game_t *gm)
{
    return game_open_mode(gm, GFX_MODE_STREAM);
}

int game_open_mode(game_t *gm, gfx_mode_t mode)
{
    memset(gm, 0, sizeof(*gm));
    gm->gfx = gfx_open_moded(mode);
    if (!gm->gfx) return -1;
    if (duneos_input_open(&gm->in) != 0) { gfx_close(gm->gfx); return -1; }
    gm->in.st.alt_latch_off = true;
    gm->topo     = &gm->in.topo;
    gm->keyboard = duneos_input_has_keyboard(gm->topo);
    gm->ui = ui_create(gm->gfx);
    if (!gm->ui) { duneos_input_close(&gm->in); gfx_close(gm->gfx); return -1; }
    ui_size(gm->ui, &gm->w, &gm->h);
    return 0;
}

void game_close(game_t *gm)
{
    if (gm->ui)  ui_destroy(gm->ui);
    duneos_input_close(&gm->in);
    if (gm->gfx) gfx_close(gm->gfx);
}

uint32_t game_now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
}

static bool take_pending(game_t *gm, uint8_t *intent)
{
    if (gm->ipend >= gm->npend) return false;
    *intent = gm->pend[gm->ipend++].kind;
    return true;
}

/* One read, translated; the batch is kept for take_pending. -1 = input gone. */
static int read_batch(game_t *gm)
{
    int n = duneos_input_read(&gm->in, gm->pend, INPUT_INTENT_BATCH_MAX);
    if (n < 0) return -1;
    gm->npend = (uint8_t)n;
    gm->ipend = 0;
    return n;
}

/* Blocking: the next intent, pending ones first. false = input gone. */
static bool next_intent(game_t *gm, uint8_t *intent)
{
    while (!take_pending(gm, intent))
        if (read_batch(gm) < 0) return false;
    return true;
}

game_event_t game_wait(game_t *gm, uint32_t period_ms, uint8_t *intent)
{
    if (take_pending(gm, intent)) return GAME_INTENT;
    if (gm->next_tick_ms == 0) gm->next_tick_ms = game_now_ms() + period_ms;

    int fd = duneos_input_fd(&gm->in);
    for (;;) {
        uint32_t now = game_now_ms();
        if ((int32_t)(gm->next_tick_ms - now) <= 0) {
            gm->next_tick_ms = now + period_ms;
            return GAME_TICK;
        }
        uint32_t wait = gm->next_tick_ms - now;

        fd_set r;
        FD_ZERO(&r);
        FD_SET(fd, &r);
        struct timeval tv = { wait / 1000, (wait % 1000) * 1000 };
        int n = select(fd + 1, &r, NULL, NULL, &tv);
        if (n < 0) return GAME_QUIT;
        if (n == 0) continue;               /* timeout → loop, next pass ticks */

        if (read_batch(gm) < 0) return GAME_QUIT;
        if (take_pending(gm, intent)) return GAME_INTENT;
        /* release, sub-step wheel count, unmapped code → same tick */
    }
}

void game_clear(game_t *gm, uint16_t color)
{
    gfx_rect(gm->gfx, 0, 0, gm->w, gm->h, color);
}

void game_cell_at(gfx_ctx_t *g, int ox, int oy, int gx, int gy, int px, uint16_t color)
{
    gfx_rect(g, ox + gx * px, oy + gy * px, px - 1, px - 1, color);
}

void game_cell(game_t *gm, int ox, int oy, int gx, int gy, int px, uint16_t color)
{
    game_cell_at(gm->gfx, ox, oy, gx, gy, px, color);
}

/* "  <label>:<what>" for each control the board has; a control the board
 * cannot produce is left out rather than named. */
static void hint(game_t *gm, char *buf, size_t len, uint8_t intent, const char *what)
{
    const char *label = duneos_input_intent_label(gm->topo, intent);
    if (!label) return;
    size_t used = strlen(buf);
    if (used < len) snprintf(buf + used, len - used, "  %s:%s", label, what);
}

game_choice_t game_over(game_t *gm, const char *title, int score)
{
    char line[48];
    if (gm->keyboard) {
        snprintf(line, sizeof(line), "score %d   any key", score);
    } else {
        snprintf(line, sizeof(line), "score %d", score);
        hint(gm, line, sizeof(line), INPUT_INTENT_VALIDATE, "again");
        hint(gm, line, sizeof(line), INPUT_INTENT_BACK, "quit");
    }
    ui_message(gm->ui, title, line);
    ui_flush(gm->ui);

    gm->npend = gm->ipend = 0;
    for (;;) {
        uint8_t intent;
        if (!next_intent(gm, &intent)) return GAME_CHOICE_QUIT;
        game_choice_t c = game_end_choice(gm->keyboard, intent);
        if (c != GAME_CHOICE_NONE) {
            gm->next_tick_ms = 0;
            return c;
        }
    }
}

game_choice_t game_pause(game_t *gm)
{
    char line[48] = "";
    hint(gm, line, sizeof(line), INPUT_INTENT_VALIDATE, "resume");
    hint(gm, line, sizeof(line), INPUT_INTENT_BACK, "quit");
    ui_message(gm->ui, "Paused", line[0] ? line + 2 : line);
    ui_flush(gm->ui);

    gm->npend = gm->ipend = 0;
    for (;;) {
        uint8_t intent;
        if (!next_intent(gm, &intent)) return GAME_CHOICE_QUIT;
        game_choice_t c = game_pause_choice(intent);
        if (c != GAME_CHOICE_NONE) {
            gm->next_tick_ms = 0;
            return c;
        }
    }
}
