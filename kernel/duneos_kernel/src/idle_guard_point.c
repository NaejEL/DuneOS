#include "duneos/idle_guard.h"
#include "duneos/osal.h"

/* sdkconfig.defaults sets CONFIG_FREERTOS_HZ=1000: the block is two whole ticks. */
static duneos_idle_guard_t s_guard;

static void idle_stamp(void)
{
    duneos_idle_guard_note_idle(&s_guard, osal_uptime_ms());
}

int duneos_idle_guard_start(void)
{
    duneos_idle_guard_init(&s_guard, osal_uptime_ms());
    int rc = osal_idle_hook_register(idle_stamp);
    if (rc < 0) duneos_idle_guard_disable(&s_guard);
    return rc;
}

void duneos_idle_guard_point(void)
{
    uint32_t ms = duneos_idle_guard_ask(&s_guard, osal_uptime_ms());
    if (ms) osal_delay_ms(ms);
}
