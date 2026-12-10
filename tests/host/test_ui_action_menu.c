/*
 * sdk/ui/ui_action_menu.c — the action menu state machine. Pure: the rendering
 * half lives in ui_action_menu_draw.c, so this runs here exactly as on target.
 */

#include "duneos/ui_action_menu.h"
#include "tassert.h"

#define IT(kind, ch)  (&(duneos_intent_t){ (kind), (ch), 0 })

#define PREV      IT(INPUT_INTENT_PREV, 0)
#define NEXT      IT(INPUT_INTENT_NEXT, 0)
#define ALT_PREV  IT(INPUT_INTENT_ALT_PREV, 0)
#define ALT_NEXT  IT(INPUT_INTENT_ALT_NEXT, 0)
#define VALIDATE  IT(INPUT_INTENT_VALIDATE, 0)
#define BACK      IT(INPUT_INTENT_BACK, 0)
#define ERASE     IT(INPUT_INTENT_ERASE, 0)
#define MENU      IT(INPUT_INTENT_MENU, 0)
#define TEXT(ch)  IT(INPUT_INTENT_TEXT, (ch))

enum { ID_A = 7, ID_B = 0, ID_C = 42 };

static const ui_action_t k_items[] = {
    { ID_A, "Rescan" },
    { ID_B, "Disconnect" },
    { ID_C, "Forget" },
};
#define N_ITEMS ((int)(sizeof(k_items) / sizeof(k_items[0])))

static ui_action_menu_t fresh(void)
{
    ui_action_menu_t m;
    ui_action_menu_init(&m, 0, 0, 100, 60, "Actions", k_items, N_ITEMS);
    return m;
}

static void test_next_and_prev_move_and_clamp(void)
{
    ui_action_menu_t m = fresh();
    CHECK_INT(m.sel, 0);

    CHECK_INT(ui_action_menu_intent(&m, PREV), UI_ACTION_MENU_NONE);
    CHECK_INT(m.sel, 0);                                   /* clamped, no wrap */

    CHECK_INT(ui_action_menu_intent(&m, NEXT), UI_ACTION_MENU_MOVED);
    CHECK_INT(ui_action_menu_intent(&m, NEXT), UI_ACTION_MENU_MOVED);
    CHECK_INT(m.sel, N_ITEMS - 1);
    CHECK_INT(ui_action_menu_intent(&m, NEXT), UI_ACTION_MENU_NONE);
    CHECK_INT(m.sel, N_ITEMS - 1);                         /* clamped, no wrap */

    CHECK_INT(ui_action_menu_intent(&m, PREV), UI_ACTION_MENU_MOVED);
    CHECK_INT(m.sel, 1);
}

static void test_the_alt_pair_moves_too(void)
{
    ui_action_menu_t m = fresh();

    CHECK_INT(ui_action_menu_intent(&m, ALT_PREV), UI_ACTION_MENU_NONE);
    CHECK_INT(m.sel, 0);
    CHECK_INT(ui_action_menu_intent(&m, ALT_NEXT), UI_ACTION_MENU_MOVED);
    CHECK_INT(ui_action_menu_intent(&m, ALT_NEXT), UI_ACTION_MENU_MOVED);
    CHECK_INT(ui_action_menu_intent(&m, ALT_NEXT), UI_ACTION_MENU_NONE);
    CHECK_INT(m.sel, N_ITEMS - 1);
    CHECK_INT(ui_action_menu_intent(&m, ALT_PREV), UI_ACTION_MENU_MOVED);
    CHECK_INT(m.sel, N_ITEMS - 2);
}

static void test_validate_returns_the_selected_id(void)
{
    ui_action_menu_t m = fresh();

    CHECK_INT(ui_action_menu_intent(&m, VALIDATE), ID_A);
    ui_action_menu_intent(&m, NEXT);
    CHECK_INT(ui_action_menu_intent(&m, VALIDATE), ID_B);   /* id 0 is an id */
    ui_action_menu_intent(&m, NEXT);
    CHECK_INT(ui_action_menu_intent(&m, VALIDATE), ID_C);
}

static void test_back_cancels(void)
{
    ui_action_menu_t m = fresh();
    ui_action_menu_intent(&m, NEXT);
    CHECK_INT(ui_action_menu_intent(&m, BACK), UI_ACTION_MENU_CANCEL);
    CHECK_INT(m.sel, 1);
}

static void test_text_erase_and_menu_are_ignored(void)
{
    ui_action_menu_t m = fresh();
    ui_action_menu_intent(&m, NEXT);

    CHECK_INT(ui_action_menu_intent(&m, TEXT('r')), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, ERASE), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, MENU), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, IT(INPUT_INTENT_NONE, 0)), UI_ACTION_MENU_NONE);
    CHECK_INT(m.sel, 1);
}

static void test_an_empty_menu_selects_nothing(void)
{
    ui_action_menu_t m;
    ui_action_menu_init(&m, 0, 0, 100, 60, 0, k_items, 0);

    CHECK_INT(ui_action_menu_intent(&m, NEXT), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, VALIDATE), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, BACK), UI_ACTION_MENU_CANCEL);

    ui_action_menu_init(&m, 0, 0, 100, 60, 0, 0, 3);       /* no items array */
    CHECK_INT(m.count, 0);
    CHECK_INT(ui_action_menu_intent(&m, VALIDATE), UI_ACTION_MENU_NONE);
}

static void test_null_arguments_are_refused_quietly(void)
{
    ui_action_menu_t m = fresh();
    CHECK_INT(ui_action_menu_intent(0, NEXT), UI_ACTION_MENU_NONE);
    CHECK_INT(ui_action_menu_intent(&m, 0), UI_ACTION_MENU_NONE);
    ui_action_menu_init(0, 0, 0, 0, 0, 0, 0, 0);           /* must not fault */
}

int main(void)
{
    test_next_and_prev_move_and_clamp();
    test_the_alt_pair_moves_too();
    test_validate_returns_the_selected_id();
    test_back_cancels();
    test_text_erase_and_menu_are_ignored();
    test_an_empty_menu_selects_nothing();
    test_null_arguments_are_refused_quietly();

    return t_report("test_ui_action_menu");
}
