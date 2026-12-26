/* The BOOT key as an input: no interrupt can watch it, so it is looked at on a timer, and what a press meant goes to
 * /dev/input/event0 as one of three ordinary keys (board.yaml `buttons:`, `pin: boot`). */
#include "btn_click.h"
#include "btn_debounce.h"
#include "drv_input_priv.h"

#include "board_config.h"
#include "duneos/hal_boot_key.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#define LOOK_MS      15u
#define DEBOUNCE_MS  10u

static const char *TAG = "duneos/btn";
static const uint16_t s_code[] = {
    [BTN_CLICK_SHORT] = DUNEOS_BOOT_KEY_SHORT, [BTN_CLICK_LONG] = DUNEOS_BOOT_KEY_LONG,
    [BTN_CLICK_DOUBLE] = DUNEOS_BOOT_KEY_DOUBLE,
};

static btn_deb_t   s_deb;
static btn_click_t s_click;

static void look(void *arg)
{
    (void)arg;
    uint32_t now = (uint32_t)(duneos_hal_monotonic_us() / 1000);
    (void)btn_deb_sample(&s_deb, duneos_hal_boot_key_down(), now, DEBOUNCE_MS);
    btn_click_kind_t kind = btn_click_step(&s_click, s_deb.reported, now, DUNEOS_BOOT_KEY_LONG_MS,
                                           DUNEOS_BOOT_KEY_DOUBLE_MS);
    if (kind == BTN_CLICK_NONE || !s_code[kind]) return;
    input_event_t ev = { .time_ms = now, .type = INPUT_EV_KEY, .code = s_code[kind], .value = INPUT_VAL_PRESS };
    drv_input_push_event(&ev);
    ev.value = INPUT_VAL_RELEASE;
    drv_input_push_event(&ev);
}

void btn_boot_start(void)
{
    btn_deb_init(&s_deb);
    uint64_t t0 = duneos_hal_monotonic_us();
    (void)duneos_hal_boot_key_down();
    unsigned cost = (unsigned)(duneos_hal_monotonic_us() - t0);
    osal_timer_t t = osal_timer_create("duneos_boot_key", LOOK_MS, true, look, NULL);
    if (!t || osal_timer_start(t) != 0) {
        klog_e(TAG, "no timer, the BOOT key is not read");
        return;
    }
    klog_i(TAG, "BOOT key ready: a look every %u ms stops both cores for %u us", LOOK_MS, cost);
}
