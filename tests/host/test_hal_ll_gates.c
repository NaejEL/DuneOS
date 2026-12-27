/*
 * The shipped ll_gates.c over a flag per gate: who opens a shared block's clock, who closes it, and that
 * every register is written under the one lock.
 */
#include <stdbool.h>
#include <stdlib.h>

#include "tassert.h"

#define __DECLARE_RCC_ATOMIC_ENV rcc_env
#include "ll_gates.c"

int g_open[PERIPH_MODULE_MAX], g_moves[PERIPH_MODULE_MAX], g_resets, g_calibration, g_locked;
unsigned g_radio_clock;

int g_lp_clock, g_lp_unlocked, g_locked_rtc;
osal_spinlock_t rtc_spinlock;
const int rtc_io_num_map[] = { -1, 2, 0, 3, 1 };

void osal_critical_enter(osal_spinlock_t *l) { CHECK(l == &rtc_spinlock); g_locked_rtc++; }
void osal_critical_exit(osal_spinlock_t *l)  { CHECK(l == &rtc_spinlock); g_locked_rtc--; }
void osal_critical_enter_safe(osal_spinlock_t *l) { CHECK(l == &s_lock); g_locked++; }
void osal_critical_exit_safe(osal_spinlock_t *l)  { CHECK(l == &s_lock); g_locked--; }

/* As PERIPH_RCC_ACQUIRE_ATOMIC and PERIPH_RCC_RELEASE_ATOMIC of ESP-IDF's periph_ctrl.h do. */
static void take(shared_periph_module_t m)
{
    uint8_t users = __wrap_periph_rcc_acquire_enter(m);
    if (users == 0) periph_ll_enable_clk_clear_rst(m);
    __wrap_periph_rcc_acquire_exit(m, users);
}
static void give(shared_periph_module_t m)
{
    uint8_t users = __wrap_periph_rcc_release_enter(m);
    if (users == 0) periph_ll_disable_clk_set_rst(m);
    __wrap_periph_rcc_release_exit(m, users);
}

static void test_the_first_opens_and_the_last_closes(void)
{
    take(PERIPH_TIMG0_MODULE);
    __wrap_periph_module_enable(PERIPH_TIMG0_MODULE);       /* the other way in, the same count */
    take(PERIPH_TIMG0_MODULE);
    CHECK(g_open[PERIPH_TIMG0_MODULE] == 1 && g_moves[PERIPH_TIMG0_MODULE] == 1);
    give(PERIPH_TIMG0_MODULE);
    give(PERIPH_TIMG0_MODULE);
    CHECK(g_open[PERIPH_TIMG0_MODULE] == 1 && g_moves[PERIPH_TIMG0_MODULE] == 1);
    give(PERIPH_TIMG0_MODULE);
    CHECK(g_open[PERIPH_TIMG0_MODULE] == 0 && g_moves[PERIPH_TIMG0_MODULE] == 2);
    CHECK_INT(g_moves[PERIPH_SARADC_MODULE], 0);
    CHECK_INT(g_locked, 0);
}

static void test_the_radio(void)
{
    __wrap_wifi_bt_common_module_enable();
    __wrap_wifi_module_enable();
    __wrap_phy_module_enable();                             /* a calibration while the WiFi runs */
    CHECK_INT(g_calibration, 1);
    CHECK(g_open[PERIPH_RNG_MODULE] && g_open[PERIPH_BT_MODULE] && g_open[PERIPH_WIFI_MODULE]);
    CHECK_INT(g_moves[PERIPH_WIFI_MODULE], 1);
    __wrap_phy_module_disable();
    CHECK(g_open[PERIPH_RNG_MODULE] && !g_open[PERIPH_BT_MODULE] && g_open[PERIPH_WIFI_MODULE]);
    __wrap_wifi_module_disable();
    CHECK(!g_open[PERIPH_WIFI_MODULE]);
    __wrap_wifi_bt_common_module_enable();
    __wrap_wifi_bt_common_module_disable();
    CHECK(g_open[PERIPH_WIFI_BT_COMMON_MODULE] && g_moves[PERIPH_WIFI_BT_COMMON_MODULE] == 1);
    __wrap_wifi_bt_common_module_disable();
    CHECK(!g_open[PERIPH_WIFI_BT_COMMON_MODULE] && g_moves[PERIPH_WIFI_BT_COMMON_MODULE] == 2);
    __wrap_phy_module_enable();                             /* and one while it does not */
    CHECK(g_open[PERIPH_WIFI_MODULE] && g_moves[PERIPH_RNG_MODULE] == 2);
    __wrap_phy_module_disable();
    CHECK(!g_open[PERIPH_WIFI_MODULE]);
    __wrap_periph_module_reset(PERIPH_WIFI_MODULE);
    CHECK_INT(g_resets, 1);
    g_radio_clock = 0x6;
    CHECK(__wrap_phy_module_has_clock_bits(0x4) && !__wrap_phy_module_has_clock_bits(0x5));
    for (int m = 0; m < PERIPH_MODULE_MAX; m++) CHECK(s_users[m] == 0 && g_moves[m] < 1000);
    CHECK_INT(g_locked, 0);
}

static void test_the_block_of_a_driver(void)
{
    int ran = 0;
    LL_PERIPH_ATOMIC() {
        ran++;
        CHECK_INT(g_locked, 1);
        (void)rcc_env;
    }
    CHECK(ran == 1 && g_locked == 0);
    __wrap_periph_rcc_enter();
    CHECK_INT(g_locked, 1);
    __wrap_periph_rcc_exit();
    CHECK_INT(g_locked, 0);
}

static void test_the_clock_of_the_rtc_pads(void)
{
    CHECK(!ll_lp_io_in_use(1) && !g_lp_clock);
    ll_lp_io_clock(1, true);
    ll_lp_io_clock(1, true);
    ll_lp_io_clock(4, true);
    CHECK(ll_lp_io_in_use(1) && ll_lp_io_in_use(4) && !ll_lp_io_in_use(3) && g_lp_clock);
    ll_lp_io_clock(1, false);
    CHECK(ll_lp_io_in_use(1));
    __wrap_io_mux_force_disable_lp_io_clock(1);             /* the pad goes back, however many had it */
    CHECK(!__wrap_io_mux_is_lp_io_in_use(1) && g_lp_clock);
    ll_lp_io_clock(1, false);                               /* one release too many */
    CHECK(!ll_lp_io_in_use(1) && g_lp_clock);
    __wrap_io_mux_enable_lp_io_clock(4, false);
    CHECK(!ll_lp_io_in_use(4) && !g_lp_clock);
    CHECK(g_locked_rtc == 0 && g_lp_unlocked == 0);
}

int main(void)
{
    test_the_first_opens_and_the_last_closes();
    test_the_radio();
    test_the_block_of_a_driver();
    test_the_clock_of_the_rtc_pads();
    return t_report("test_hal_ll_gates");
}
