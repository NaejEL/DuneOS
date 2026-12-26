/*
 * esp_timer_dsched.c — esp_timer.h over the scheduler core. Its clock is the scheduler's own: counter 0 of SYSTIMER,
 * started here before anything reads the time. The callbacks run in the scheduler's timer service, one after the other,
 * as they did in ESP-IDF's timer task.
 */
#include "duneos/dsched.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_private/esp_timer_private.h"
#include "esp_private/periph_ctrl.h"
#include "esp_private/startup_internal.h"
#include "esp_private/systimer.h"
#include "esp_timer.h"
#include "esp_timer_impl.h"
#include "hal/systimer_hal.h"
#include "hal/systimer_ll.h"

struct esp_timer {
    dsched_timer_t t;
};

/* --- The clock ------------------------------------------------------------------------------- */

static systimer_hal_context_t s_hal;

esp_err_t esp_timer_early_init(void)
{
    PERIPH_RCC_ACQUIRE_ATOMIC(PERIPH_SYSTIMER_MODULE, ref_count) {
        if (ref_count == 0) {
            systimer_ll_enable_bus_clock(true);
            systimer_ll_reset_register();
            systimer_ll_enable_sys_clock(true);
        }
    }
    systimer_hal_init(&s_hal);
    systimer_hal_enable_counter(&s_hal, SYSTIMER_COUNTER_ESPTIMER);
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        systimer_hal_counter_can_stall_by_cpu(&s_hal, SYSTIMER_COUNTER_ESPTIMER, c, true);
    }
    esp_timer_impl_init_system_time();
    return ESP_OK;
}

ESP_SYSTEM_INIT_FN(esp_timer_init_nonos, CORE, BIT(0), 101)
{
    return esp_timer_early_init();
}

/* ESP-IDF's link asks for this file by this name. */
void esp_timer_init_include_func(void)
{
}

int64_t IRAM_ATTR esp_timer_impl_get_time(void)
{
    return (int64_t)dsched_port_now_us();
}

int64_t esp_timer_get_time(void) __attribute__((alias("esp_timer_impl_get_time")));

/* Light sleep sets the clock to the time that passed. DuneOS never sleeps that way (it would have to move the alarms
 * too), but ESP-IDF's sleep code, which deep sleep needs, is linked with it. */
void esp_timer_private_set(uint64_t us)
{
    systimer_ll_set_counter_value(s_hal.dev, SYSTIMER_COUNTER_ESPTIMER, us * 16u);
    systimer_ll_apply_counter_value(s_hal.dev, SYSTIMER_COUNTER_ESPTIMER);
}

static dsched_irq_t s_level;

void esp_timer_private_lock(void)
{
    s_level = dsched_port_irq_off();
}

void esp_timer_private_unlock(void)
{
    dsched_port_irq_restore(s_level);
}

/* --- Timers ---------------------------------------------------------------------------------- */

esp_err_t esp_timer_create(const esp_timer_create_args_t *args, esp_timer_handle_t *out)
{
    if (args == NULL || args->callback == NULL || out == NULL || args->dispatch_method != ESP_TIMER_TASK) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_timer_handle_t t = heap_caps_malloc(sizeof *t, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (t == NULL) {
        return ESP_ERR_NO_MEM;
    }
    dsched_timer_init(&t->t, args->callback, args->arg);
    *out = t;
    return ESP_OK;
}

static esp_err_t start(esp_timer_handle_t t, uint64_t delay_us, uint32_t period_us)
{
    if (t == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (dsched_timer_active(&t->t)) {
        return ESP_ERR_INVALID_STATE;
    }
    return dsched_timer_start(&t->t, delay_us, period_us) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t delay_us)
{
    return start(t, delay_us, 0);
}

/* The scheduler keeps a period in 32 bits of microseconds: 71 minutes. */
esp_err_t esp_timer_start_periodic(esp_timer_handle_t t, uint64_t period_us)
{
    return period_us == 0u || period_us > UINT32_MAX ? ESP_ERR_INVALID_ARG : start(t, period_us, (uint32_t)period_us);
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    if (t == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!dsched_timer_active(&t->t)) {
        return ESP_ERR_INVALID_STATE;
    }
    dsched_timer_stop(&t->t);
    return ESP_OK;
}

esp_err_t esp_timer_delete(esp_timer_handle_t t)
{
    if (t == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (dsched_timer_active(&t->t)) {
        return ESP_ERR_INVALID_STATE;
    }
    /* A callback that has begun ends before the storage goes; one that deletes its own timer has nothing to wait for. */
    while (dsched_timer_stop(&t->t) != 0) {
        dsched_sleep_us(1000);
    }
    heap_caps_free(t);
    return ESP_OK;
}
