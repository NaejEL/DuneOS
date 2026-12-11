#pragma once

/*
 * game_intents — what an intent means to snake and tetris, as pure decisions.
 *
 * No fd, no gfx, no ESP-IDF, no FreeRTOS: tests/host compiles game_intents.c
 * with the host CC (test_game_intents). libgame and the two games call it; the
 * games only carry out the action they get back.
 *
 * `keyboard` is duneos_input_has_keyboard() for the board. It is the only way
 * to tell absolute steering from relative steering: keyboard Up/Down and the
 * wheel both arrive as PREV/NEXT, and keyboard Left/Right as the ALT pair
 * (ADR 042, INPUT-03c amendment). A board with both a keyboard and a wheel
 * takes the keyboard branch.
 */

#include <stdbool.h>
#include <stdint.h>

/* ----- shared: pause and game over ---------------------------------------- */

typedef enum {
    GAME_CHOICE_NONE = 0,
    GAME_CHOICE_RESUME,
    GAME_CHOICE_RESTART,
    GAME_CHOICE_QUIT,
} game_choice_t;

/* While paused: VALIDATE (or MENU, a slightly slow press) resumes, BACK quits,
 * the wheel and everything else is ignored. Same on every board. */
game_choice_t game_pause_choice(uint8_t intent);

/* On the game-over screen. Keyboard: BACK quits, any other intent restarts
 * ("any key"). Wheel board: VALIDATE or MENU restarts, BACK quits, the wheel
 * is ignored so a stray notch does not throw the score screen away. */
game_choice_t game_end_choice(bool keyboard, uint8_t intent);

/* ----- tetris ------------------------------------------------------------- */

typedef enum {
    TETRIS_NONE = 0,
    TETRIS_LEFT,
    TETRIS_RIGHT,
    TETRIS_ROTATE,
    TETRIS_SOFT_DROP,
    TETRIS_HARD_DROP,
    TETRIS_PAUSE,
    TETRIS_QUIT,
} tetris_action_t;

tetris_action_t tetris_action(bool keyboard, uint8_t intent);

/* ----- snake -------------------------------------------------------------- */

typedef enum {
    SNAKE_NONE = 0,
    SNAKE_UP,
    SNAKE_DOWN,
    SNAKE_LEFT,
    SNAKE_RIGHT,
    SNAKE_TURN_LEFT,
    SNAKE_TURN_RIGHT,
    SNAKE_PAUSE,
    SNAKE_QUIT,
} snake_action_t;

snake_action_t snake_action(bool keyboard, uint8_t intent);

#define SNAKE_TURN_QUEUE 2

/*
 * Heading of the snake plus what is waiting for the next tick. Screen
 * coordinates: y grows downwards, so (1,0) is right and (0,1) is down.
 *
 * Keyboard (absolute): one pending heading, the last key wins, and a reversal
 * against the CURRENT heading is refused — the pre-INPUT-03c set_dir.
 * Wheel (relative): up to SNAKE_TURN_QUEUE turns, each relative to the last
 * queued heading, applied one per tick; a further turn in the same tick is
 * dropped. Two fast notches are therefore a U-turn over two steps, as two
 * quick arrows are on a keyboard.
 */
typedef struct {
    int dx, dy;
    int qdx[SNAKE_TURN_QUEUE], qdy[SNAKE_TURN_QUEUE];
    int nq;
} snake_steer_t;

void snake_steer_reset(snake_steer_t *s, int dx, int dy);
void snake_steer_absolute(snake_steer_t *s, int ndx, int ndy);
void snake_steer_turn(snake_steer_t *s, bool clockwise);

/* Apply the next pending heading, if any. Called once per step. */
void snake_steer_tick(snake_steer_t *s);
