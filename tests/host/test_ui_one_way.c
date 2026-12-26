/* A board whose one button only says "next": every list comes back to its first line after the last. */
#include "duneos/ui_action_menu.h"
#include "duneos/ui_step.h"
#include "tassert.h"

int main(void)
{
    CHECK_INT(ui_step(0, 1, 3), 1);
    CHECK_INT(ui_step(2, 1, 3), 0);
    CHECK_INT(ui_step(0, -1, 3), 0);
    CHECK_INT(ui_step(0, 1, 1), 0);
    CHECK_INT(ui_step(0, 1, 0), 0);
    CHECK_INT(ui_step(0, 1, -2), 0);

    static const ui_action_t items[] = { { 7, "a" }, { 8, "b" } };
    const duneos_intent_t next = { .kind = INPUT_INTENT_NEXT }, ok = { .kind = INPUT_INTENT_VALIDATE };
    ui_action_menu_t m;
    ui_action_menu_init(&m, 0, 0, 100, 60, "t", items, 2);
    CHECK_INT(ui_action_menu_intent(&m, &next), UI_ACTION_MENU_MOVED);
    CHECK_INT(ui_action_menu_intent(&m, &ok), 8);
    CHECK_INT(ui_action_menu_intent(&m, &next), UI_ACTION_MENU_MOVED);
    CHECK_INT(ui_action_menu_intent(&m, &ok), 7);
    ui_action_menu_init(&m, 0, 0, 100, 60, "t", items, 1);
    CHECK_INT(ui_action_menu_intent(&m, &next), UI_ACTION_MENU_NONE);
    return t_report("test_ui_one_way");
}
