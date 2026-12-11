/*
 * sdk/game/game_intents.c — what an intent means to snake and tetris, compiled
 * from the SHIPPED source. Pure: no fd, no gfx, no ESP-IDF, no FreeRTOS.
 *
 * The board shapes are built here, not read from a generated header (LEG-38),
 * and the keyboard/wheel branch is taken from duneos_input_has_keyboard() on
 * them exactly as libgame takes it, so the table is checked against the real
 * branch and not against a boolean the test made up.
 */

#include <string.h>

#include "duneos/game_intents.h"
#include "duneos/input.h"
#include "tassert.h"

static input_topology_t keyboard_topo(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.flags     = INPUT_TOPO_KEYBOARD;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    return t;
}

/* The T-Embed: one primary axis, knob = VALIDATE with intent_long MENU, side
 * key = BACK. */
static input_topology_t wheel_topo(void)
{
    input_topology_t t;
    memset(&t, 0, sizeof(t));
    t.version   = INPUT_TOPOLOGY_VERSION;
    t.batch_max = INPUT_INTENT_BATCH_MAX;
    t.n_axes    = 1;
    t.axes[0].code            = REL_WHEEL;
    t.axes[0].intent_neg      = INPUT_INTENT_PREV;
    t.axes[0].intent_pos      = INPUT_INTENT_NEXT;
    t.axes[0].counts_per_step = 1;
    t.n_keys = 2;
    t.keys[0].code        = KEY_ENTER;
    t.keys[0].intent      = INPUT_INTENT_VALIDATE;
    t.keys[0].intent_long = INPUT_INTENT_MENU;
    t.keys[0].long_ms     = 600;
    t.keys[1].code        = KEY_ESC;
    t.keys[1].intent      = INPUT_INTENT_BACK;
    return t;
}

static bool kbd(void)
{
    input_topology_t t = keyboard_topo();
    return duneos_input_has_keyboard(&t);
}

static bool wheel(void)
{
    input_topology_t t = wheel_topo();
    return duneos_input_has_keyboard(&t);
}

static const uint8_t k_moves[] = {
    INPUT_INTENT_PREV, INPUT_INTENT_NEXT,
    INPUT_INTENT_ALT_PREV, INPUT_INTENT_ALT_NEXT,
};

/* ----- the Scope §2 table: tetris ---------------------------------------- */

static void test_tetris_keyboard_rows(void)
{
    CHECK(kbd());
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_PREV),     TETRIS_ROTATE);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_NEXT),     TETRIS_SOFT_DROP);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_ALT_PREV), TETRIS_LEFT);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_ALT_NEXT), TETRIS_RIGHT);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_VALIDATE), TETRIS_ROTATE);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_BACK),     TETRIS_QUIT);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_TEXT),     TETRIS_NONE);
    CHECK_INT(tetris_action(kbd(), INPUT_INTENT_NONE),     TETRIS_NONE);
}

static void test_tetris_wheel_rows(void)
{
    CHECK(!wheel());
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_PREV),     TETRIS_LEFT);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_NEXT),     TETRIS_RIGHT);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_ALT_PREV), TETRIS_LEFT);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_ALT_NEXT), TETRIS_RIGHT);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_VALIDATE), TETRIS_ROTATE);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_MENU),     TETRIS_HARD_DROP);
    CHECK_INT(tetris_action(wheel(), INPUT_INTENT_BACK),     TETRIS_PAUSE);
}

/* ----- the Scope §2 table: snake ----------------------------------------- */

static void test_snake_keyboard_rows(void)
{
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_PREV),     SNAKE_UP);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_NEXT),     SNAKE_DOWN);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_ALT_PREV), SNAKE_LEFT);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_ALT_NEXT), SNAKE_RIGHT);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_VALIDATE), SNAKE_PAUSE);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_BACK),     SNAKE_QUIT);
    CHECK_INT(snake_action(kbd(), INPUT_INTENT_TEXT),     SNAKE_NONE);
}

static void test_snake_wheel_rows(void)
{
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_NEXT),     SNAKE_TURN_RIGHT);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_ALT_NEXT), SNAKE_TURN_RIGHT);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_PREV),     SNAKE_TURN_LEFT);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_ALT_PREV), SNAKE_TURN_LEFT);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_VALIDATE), SNAKE_PAUSE);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_MENU),     SNAKE_PAUSE);
    CHECK_INT(snake_action(wheel(), INPUT_INTENT_BACK),     SNAKE_PAUSE);
}

/* ----- snake steering ---------------------------------------------------- */

static void check_heading(const snake_steer_t *s, int dx, int dy)
{
    CHECK_INT(s->dx, dx);
    CHECK_INT(s->dy, dy);
}

/* What the game does with one intent, so the steering is driven through the
 * mapping and not around it. */
static void apply(snake_steer_t *s, bool keyboard, uint8_t intent)
{
    switch (snake_action(keyboard, intent)) {
    case SNAKE_UP:         snake_steer_absolute(s, 0, -1); break;
    case SNAKE_DOWN:       snake_steer_absolute(s, 0,  1); break;
    case SNAKE_LEFT:       snake_steer_absolute(s, -1, 0); break;
    case SNAKE_RIGHT:      snake_steer_absolute(s, 1,  0); break;
    case SNAKE_TURN_LEFT:  snake_steer_turn(s, false); break;
    case SNAKE_TURN_RIGHT: snake_steer_turn(s, true); break;
    default: break;
    }
}

static void test_snake_wheel_turns_are_relative(void)
{
    snake_steer_t s;

    snake_steer_reset(&s, 1, 0);
    apply(&s, wheel(), INPUT_INTENT_NEXT);
    snake_steer_tick(&s);
    check_heading(&s, 0, 1);

    snake_steer_reset(&s, 1, 0);
    apply(&s, wheel(), INPUT_INTENT_PREV);
    snake_steer_tick(&s);
    check_heading(&s, 0, -1);

    /* Four clockwise notches, one per tick: down, left, up, right. */
    snake_steer_reset(&s, 1, 0);
    const int want[4][2] = { {0, 1}, {-1, 0}, {0, -1}, {1, 0} };
    for (int i = 0; i < 4; i++) {
        apply(&s, wheel(), INPUT_INTENT_NEXT);
        snake_steer_tick(&s);
        check_heading(&s, want[i][0], want[i][1]);
    }
}

static void test_snake_two_queued_turns_are_a_u_turn(void)
{
    snake_steer_t s;
    snake_steer_reset(&s, 1, 0);

    apply(&s, wheel(), INPUT_INTENT_NEXT);
    apply(&s, wheel(), INPUT_INTENT_NEXT);
    apply(&s, wheel(), INPUT_INTENT_NEXT);   /* third in the same tick: dropped */

    snake_steer_tick(&s);
    check_heading(&s, 0, 1);
    snake_steer_tick(&s);
    check_heading(&s, -1, 0);
    snake_steer_tick(&s);
    check_heading(&s, -1, 0);
}

static void test_snake_turns_queue_relative_to_the_last_queued(void)
{
    snake_steer_t s;
    snake_steer_reset(&s, 1, 0);

    apply(&s, wheel(), INPUT_INTENT_NEXT);
    apply(&s, wheel(), INPUT_INTENT_PREV);
    snake_steer_tick(&s);
    check_heading(&s, 0, 1);
    snake_steer_tick(&s);
    check_heading(&s, 1, 0);
}

static void test_snake_keyboard_refuses_a_reversal(void)
{
    snake_steer_t s;
    snake_steer_reset(&s, 1, 0);

    apply(&s, kbd(), INPUT_INTENT_ALT_PREV);   /* Left against heading right */
    snake_steer_tick(&s);
    check_heading(&s, 1, 0);

    /* Against the CURRENT heading, not the pending one: heading right, Up
     * then Left in the same tick. Against the pending Up, Left would be a
     * legal turn; against the current heading it is a reversal, refused, so
     * Up stays pending, as the old set_dir did. */
    apply(&s, kbd(), INPUT_INTENT_PREV);
    apply(&s, kbd(), INPUT_INTENT_ALT_PREV);
    snake_steer_tick(&s);
    check_heading(&s, 0, -1);

    /* The last legal key in a tick wins. */
    apply(&s, kbd(), INPUT_INTENT_ALT_PREV);
    apply(&s, kbd(), INPUT_INTENT_ALT_NEXT);
    snake_steer_tick(&s);
    check_heading(&s, 1, 0);

    /* A key matching the heading is a no-op. */
    apply(&s, kbd(), INPUT_INTENT_ALT_NEXT);
    snake_steer_tick(&s);
    check_heading(&s, 1, 0);
}

static void test_snake_tick_without_input_keeps_the_heading(void)
{
    snake_steer_t s;
    snake_steer_reset(&s, 0, -1);
    snake_steer_tick(&s);
    check_heading(&s, 0, -1);
}

/* ----- pause and game over ----------------------------------------------- */

static void test_pause_ignores_moves(void)
{
    for (size_t i = 0; i < sizeof(k_moves); i++)
        CHECK_INT(game_pause_choice(k_moves[i]), GAME_CHOICE_NONE);
    CHECK_INT(game_pause_choice(INPUT_INTENT_VALIDATE), GAME_CHOICE_RESUME);
    CHECK_INT(game_pause_choice(INPUT_INTENT_MENU),     GAME_CHOICE_RESUME);
    CHECK_INT(game_pause_choice(INPUT_INTENT_BACK),     GAME_CHOICE_QUIT);
    CHECK_INT(game_pause_choice(INPUT_INTENT_TEXT),     GAME_CHOICE_NONE);
    CHECK_INT(game_pause_choice(INPUT_INTENT_NONE),     GAME_CHOICE_NONE);
}

static void test_end_screen_on_a_wheel_board(void)
{
    for (size_t i = 0; i < sizeof(k_moves); i++)
        CHECK_INT(game_end_choice(wheel(), k_moves[i]), GAME_CHOICE_NONE);
    CHECK_INT(game_end_choice(wheel(), INPUT_INTENT_VALIDATE), GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(wheel(), INPUT_INTENT_MENU),     GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(wheel(), INPUT_INTENT_BACK),     GAME_CHOICE_QUIT);
}

static void test_end_screen_on_a_keyboard_is_any_key(void)
{
    for (size_t i = 0; i < sizeof(k_moves); i++)
        CHECK_INT(game_end_choice(kbd(), k_moves[i]), GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(kbd(), INPUT_INTENT_VALIDATE), GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(kbd(), INPUT_INTENT_TEXT),     GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(kbd(), INPUT_INTENT_ERASE),    GAME_CHOICE_RESTART);
    CHECK_INT(game_end_choice(kbd(), INPUT_INTENT_BACK),     GAME_CHOICE_QUIT);
    CHECK_INT(game_end_choice(kbd(), INPUT_INTENT_NONE),     GAME_CHOICE_NONE);
}

/* The hints the two screens print must exist on both boards — and never be a
 * keyboard name on the wheel board. */
static void test_hint_labels_exist(void)
{
    input_topology_t k = keyboard_topo(), w = wheel_topo();
    const uint8_t named[] = { INPUT_INTENT_VALIDATE, INPUT_INTENT_BACK };
    for (size_t i = 0; i < sizeof(named); i++) {
        CHECK(duneos_input_intent_label(&k, named[i]) != 0);
        const char *s = duneos_input_intent_label(&w, named[i]);
        CHECK(s != 0 && strcmp(s, "Enter") != 0 && strcmp(s, "Esc") != 0);
    }
}

int main(void)
{
    test_tetris_keyboard_rows();
    test_tetris_wheel_rows();
    test_snake_keyboard_rows();
    test_snake_wheel_rows();

    test_snake_wheel_turns_are_relative();
    test_snake_two_queued_turns_are_a_u_turn();
    test_snake_turns_queue_relative_to_the_last_queued();
    test_snake_keyboard_refuses_a_reversal();
    test_snake_tick_without_input_keeps_the_heading();

    test_pause_ignores_moves();
    test_end_screen_on_a_wheel_board();
    test_end_screen_on_a_keyboard_is_any_key();
    test_hint_labels_exist();

    return t_report("test_game_intents");
}
