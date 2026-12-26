#include "input_work.h"

#include "duneos/hal_gpio.h"
#include "duneos/osal.h"

#include <errno.h>

#define INPUT_WORK_MAX          2
#define INPUT_WORK_STACK_BYTES  2560u
#define INPUT_WORK_PRIORITY     4u

static input_work_fn s_fn[INPUT_WORK_MAX];
static volatile int  s_count;
static osal_sem_t    s_kick;

static void input_work_isr(void *arg)
{
    (void)arg;
    bool woken = false;
    osal_sem_give_from_isr(s_kick, &woken);
    osal_yield_from_isr(woken);
}

static void input_work_task(void *arg)
{
    (void)arg;
    uint32_t wait = 0;
    for (;;) {
        osal_sem_take(s_kick, wait);
        wait = INPUT_WORK_IDLE;
        for (int i = 0; i < s_count; i++) {
            uint32_t next = s_fn[i]();
            if (next < wait) wait = next;
        }
    }
}

int input_work_add(input_work_fn fn, int irq_pin)
{
    if (s_count >= INPUT_WORK_MAX) return -ENOSPC;
    if (!s_kick) {
        s_kick = osal_sem_create_binary();
        osal_task_config_t cfg = {
            .name       = "duneos_input",
            .func       = input_work_task,
            .stack_size = INPUT_WORK_STACK_BYTES,
            .priority   = INPUT_WORK_PRIORITY,
        };
        if (!s_kick || osal_task_create(&cfg, NULL) != 0) return -ENOMEM;
    }
    s_fn[s_count] = fn;
    s_count++;
    duneos_hal_gpio_set_dir(irq_pin, DUNEOS_GPIO_DIR_INPUT);
    if (duneos_hal_gpio_set_intr(irq_pin, DUNEOS_GPIO_INTR_NEGEDGE, input_work_isr, NULL) != 0)
        return -EIO;
    osal_sem_give(s_kick);
    return 0;
}
