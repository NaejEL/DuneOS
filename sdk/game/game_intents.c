/*
 * game_intents — see <duneos/game_intents.h>. Pure by contract.
 */

#include "duneos/game_intents.h"
#include "duneos/input_ioctl.h"

game_choice_t game_pause_choice(uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_VALIDATE:
    case INPUT_INTENT_MENU:     return GAME_CHOICE_RESUME;
    case INPUT_INTENT_BACK:     return GAME_CHOICE_QUIT;
    default:                    return GAME_CHOICE_NONE;
    }
}

game_choice_t game_end_choice(bool keyboard, uint8_t intent)
{
    if (intent == INPUT_INTENT_BACK) return GAME_CHOICE_QUIT;
    if (keyboard)
        return intent == INPUT_INTENT_NONE ? GAME_CHOICE_NONE : GAME_CHOICE_RESTART;
    switch (intent) {
    case INPUT_INTENT_VALIDATE:
    case INPUT_INTENT_MENU:     return GAME_CHOICE_RESTART;
    default:                    return GAME_CHOICE_NONE;
    }
}

tetris_action_t tetris_action(bool keyboard, uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_PREV:     return keyboard ? TETRIS_ROTATE : TETRIS_LEFT;
    case INPUT_INTENT_NEXT:     return keyboard ? TETRIS_SOFT_DROP : TETRIS_RIGHT;
    case INPUT_INTENT_ALT_PREV: return TETRIS_LEFT;
    case INPUT_INTENT_ALT_NEXT: return TETRIS_RIGHT;
    case INPUT_INTENT_VALIDATE: return TETRIS_ROTATE;
    case INPUT_INTENT_MENU:     return TETRIS_HARD_DROP;
    /* The keyboard keeps Esc = quit; the side key pauses first, so a stray
     * press does not end a game, and quits from the pause screen. */
    case INPUT_INTENT_BACK:     return keyboard ? TETRIS_QUIT : TETRIS_PAUSE;
    default:                    return TETRIS_NONE;
    }
}

snake_action_t snake_action(bool keyboard, uint8_t intent)
{
    switch (intent) {
    case INPUT_INTENT_PREV:     return keyboard ? SNAKE_UP    : SNAKE_TURN_LEFT;
    case INPUT_INTENT_NEXT:     return keyboard ? SNAKE_DOWN  : SNAKE_TURN_RIGHT;
    case INPUT_INTENT_ALT_PREV: return keyboard ? SNAKE_LEFT  : SNAKE_TURN_LEFT;
    case INPUT_INTENT_ALT_NEXT: return keyboard ? SNAKE_RIGHT : SNAKE_TURN_RIGHT;
    case INPUT_INTENT_VALIDATE:
    case INPUT_INTENT_MENU:     return SNAKE_PAUSE;
    case INPUT_INTENT_BACK:     return keyboard ? SNAKE_QUIT : SNAKE_PAUSE;
    default:                    return SNAKE_NONE;
    }
}

void snake_steer_reset(snake_steer_t *s, int dx, int dy)
{
    s->dx = dx;
    s->dy = dy;
    s->nq = 0;
}

void snake_steer_absolute(snake_steer_t *s, int ndx, int ndy)
{
    if (ndx == -s->dx && ndy == -s->dy) return;
    s->qdx[0] = ndx;
    s->qdy[0] = ndy;
    s->nq = 1;
}

void snake_steer_turn(snake_steer_t *s, bool clockwise)
{
    if (s->nq >= SNAKE_TURN_QUEUE) return;
    int hx = s->nq ? s->qdx[s->nq - 1] : s->dx;
    int hy = s->nq ? s->qdy[s->nq - 1] : s->dy;
    s->qdx[s->nq] = clockwise ? -hy : hy;
    s->qdy[s->nq] = clockwise ? hx : -hx;
    s->nq++;
}

void snake_steer_tick(snake_steer_t *s)
{
    if (s->nq == 0) return;
    s->dx = s->qdx[0];
    s->dy = s->qdy[0];
    for (int i = 1; i < s->nq; i++) {
        s->qdx[i - 1] = s->qdx[i];
        s->qdy[i - 1] = s->qdy[i];
    }
    s->nq--;
}
