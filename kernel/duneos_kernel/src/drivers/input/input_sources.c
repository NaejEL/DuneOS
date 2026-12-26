#include "input_sources.h"
#include "input_sleep.h"

#include "board_config.h"

#ifdef DUNEOS_HAVE_ENCODER
void enc_sleep_enter(void);
void enc_sleep_leave(void);
bool enc_wake_active(void);
#endif

#ifdef DUNEOS_BTN_GPIO_COUNT
void btn_irq_start(void);
void btn_irq_sleep_enter(void);
void btn_irq_sleep_leave(void);
bool btn_irq_wake_active(void);
#endif

#ifdef CONFIG_DUNEOS_DRV_INPUT_BOOT_KEY
void btn_boot_start(void);
#endif

static input_sleep_t s_sleep;
static bool          s_started;

void input_sources_start(bool safe_boot)
{
    if (s_started)
        return;
    s_started = true;
    input_sleep_init(&s_sleep, safe_boot);
#ifdef DUNEOS_BTN_GPIO_COUNT
    btn_irq_start();
#endif
#ifdef CONFIG_DUNEOS_DRV_INPUT_BOOT_KEY
    btn_boot_start();
#endif
}

bool input_sources_sleeping(void)
{
    return s_sleep.ready;
}

bool input_sources_wake_active(void)
{
    bool active = false;
#ifdef DUNEOS_HAVE_ENCODER
    active = active || enc_wake_active();
#endif
#ifdef DUNEOS_BTN_GPIO_COUNT
    active = active || btn_irq_wake_active();
#endif
    return active;
}

void input_sources_step(screen_idle_transition_t transition, bool line_active)
{
    switch (input_sleep_step(&s_sleep, transition, line_active)) {
    case INPUT_SLEEP_ENTER:
#ifdef DUNEOS_BTN_GPIO_COUNT
        btn_irq_sleep_enter();
#endif
#ifdef DUNEOS_HAVE_ENCODER
        enc_sleep_enter();
#endif
        break;
    case INPUT_SLEEP_LEAVE:
#ifdef DUNEOS_HAVE_ENCODER
        enc_sleep_leave();
#endif
#ifdef DUNEOS_BTN_GPIO_COUNT
        btn_irq_sleep_leave();
#endif
        break;
    case INPUT_SLEEP_STAY:
        break;
    }
}
