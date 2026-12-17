#include "duneos/boot.h"

/* ESP-IDF calls this on main_task. Returning ends the task and frees its stack and
 * TCB (app_startup.c, RAM-03), which is what the boot core relies on once the
 * services are launched. */
void app_main(void)
{
    duneos_boot_run();
}
