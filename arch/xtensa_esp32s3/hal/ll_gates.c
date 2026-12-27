/*
 * ll_gates.c — the one owner of the peripherals' clock and reset gates (ADR 085, ll_gates.h). The link
 * sends to it ESP-IDF's names for them (arch.cmake): the timers, the watchdogs, the PHY, the WiFi and the
 * drivers still in the image. The radio's own gates exist on the ESP32 and the ESP32-S3 only; the
 * ESP32-P4 has no radio, and there the names have no caller.
 */
#include "ll_gates.h"

#include <stdbool.h>
#include <stdint.h>

#include "duneos/osal.h"
#include "esp_attr.h"
#include "ll_idf.h"
#include "sdkconfig.h"
#include "soc/periph_defs.h"
#include "soc/soc_caps.h"

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;
static uint8_t         s_users[PERIPH_MODULE_MAX];

/* In internal RAM, with the counted calls and the radio's common clock: ESP-IDF's sleep code and the radio's
 * interrupt move those with the flash off. Nothing that calls the others is in internal RAM. */
__attribute__((noinline)) void IRAM_ATTR ll_gates_enter(void)
{
    osal_critical_enter_safe(&s_lock);
}

__attribute__((noinline)) void IRAM_ATTR ll_gates_exit(void)
{
    osal_critical_exit_safe(&s_lock);
}

void __wrap_periph_rcc_enter(void) __attribute__((alias("ll_gates_enter")));
void __wrap_periph_rcc_exit(void) __attribute__((alias("ll_gates_exit")));

/* The caller opens or closes the gate itself between the two calls, when the count it is given is 0: how
 * many users there were for an acquire, how many are left for a release. */
uint8_t IRAM_ATTR __wrap_periph_rcc_acquire_enter(shared_periph_module_t block)
{
    ll_gates_enter();
    return s_users[block];
}

void IRAM_ATTR __wrap_periph_rcc_acquire_exit(shared_periph_module_t block, uint8_t users)
{
    s_users[block] = (uint8_t)(users + 1u);
    ll_gates_exit();
}

uint8_t IRAM_ATTR __wrap_periph_rcc_release_enter(shared_periph_module_t block)
{
    ll_gates_enter();
    return (uint8_t)(s_users[block] - 1u);
}

void IRAM_ATTR __wrap_periph_rcc_release_exit(shared_periph_module_t block, uint8_t users)
{
    s_users[block] = users;
    ll_gates_exit();
}

#if !SOC_MODEM_CLOCK_IS_INDEPENDENT && SOC_WIFI_SUPPORTED

#include "hal/clk_gate_ll.h"
#include "soc/dport_access.h"

/* One more user, or one less: true when the gate has to move. */
static inline __attribute__((always_inline)) bool first_in(shared_periph_module_t block)
{
    return s_users[block]++ == 0;
}

static inline __attribute__((always_inline)) bool last_out(shared_periph_module_t block)
{
    return --s_users[block] == 0;
}

void __wrap_periph_module_enable(shared_periph_module_t block)
{
    ll_gates_enter();
    if (first_in(block))
        periph_ll_enable_clk_clear_rst(block);
    ll_gates_exit();
}

void __wrap_periph_module_reset(shared_periph_module_t block)
{
    ll_gates_enter();
    periph_ll_reset(block);
    ll_gates_exit();
}

void IRAM_ATTR __wrap_wifi_bt_common_module_enable(void)
{
    ll_gates_enter();
    if (first_in(PERIPH_WIFI_BT_COMMON_MODULE))
        periph_ll_wifi_bt_module_enable_clk();
    ll_gates_exit();
}

void IRAM_ATTR __wrap_wifi_bt_common_module_disable(void)
{
    ll_gates_enter();
    if (last_out(PERIPH_WIFI_BT_COMMON_MODULE))
        periph_ll_wifi_bt_module_disable_clk();
    ll_gates_exit();
}

void ll_wifi_clock_on(void)
{
    ll_gates_enter();
    if (first_in(PERIPH_WIFI_MODULE))
        periph_ll_wifi_module_enable_clk_clear_rst();
    ll_gates_exit();
}

void ll_wifi_clock_off(void)
{
    ll_gates_enter();
    if (last_out(PERIPH_WIFI_MODULE))
        periph_ll_wifi_module_disable_clk_set_rst();
    ll_gates_exit();
}

void ll_wifi_reset(void)
{
    __wrap_periph_module_reset(PERIPH_WIFI_MODULE);
}

void __wrap_wifi_module_enable(void) __attribute__((alias("ll_wifi_clock_on")));
void __wrap_wifi_module_disable(void) __attribute__((alias("ll_wifi_clock_off")));

/* Around a calibration of the PHY: its own clock and the random generator's stay on after it, the WiFi's
 * and the Bluetooth's go back to their users. */
void __wrap_phy_module_enable(void)
{
    ll_gates_enter();
    periph_ll_phy_calibration_module_enable_clk_clear_rst();
    if (first_in(PERIPH_RNG_MODULE))
        periph_ll_enable_clk_clear_rst(PERIPH_RNG_MODULE);
    if (first_in(PERIPH_WIFI_MODULE))
        periph_ll_wifi_module_enable_clk_clear_rst();
    if (first_in(PERIPH_BT_MODULE))
        periph_ll_enable_clk_clear_rst(PERIPH_BT_MODULE);
    ll_gates_exit();
}

void __wrap_phy_module_disable(void)
{
    ll_gates_enter();
    if (last_out(PERIPH_BT_MODULE))
        periph_ll_disable_clk_set_rst(PERIPH_BT_MODULE);
    if (last_out(PERIPH_WIFI_MODULE))
        periph_ll_wifi_module_disable_clk_set_rst();
    s_users[PERIPH_RNG_MODULE]--;
    ll_gates_exit();
}

bool __wrap_phy_module_has_clock_bits(uint32_t mask)
{
    return (DPORT_REG_READ(periph_ll_get_clk_en_reg(PERIPH_WIFI_BT_COMMON_MODULE)) & mask) == mask;
}

#endif

/* ----- the RTC pads ----- */

#if SOC_LP_IO_CLOCK_IS_INDEPENDENT

#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"

static uint8_t s_lp_users[SOC_RTCIO_PIN_COUNT];

/* The lock of the RTC registers, which hal_gpio.c holds already when it gives a pad back: taken first,
 * always, and the gates' lock inside it where the clock's bit is among the gates. */
extern osal_spinlock_t rtc_spinlock;

static void lp_io_users(int gpio, int more)
{
    uint8_t *users = &s_lp_users[rtc_io_num_map[gpio]];
    bool any = false;
    osal_critical_enter(&rtc_spinlock);
    *users = (uint8_t)(more == 0 || *users + more < 0 ? 0 : *users + more);
    for (int i = 0; i < SOC_RTCIO_PIN_COUNT; i++)
        any |= s_lp_users[i] != 0;
#if CONFIG_IDF_TARGET_ESP32P4
    ll_gates_enter();
    rtcio_ll_enable_io_clock(any);
    ll_gates_exit();
#else
    rtcio_ll_enable_io_clock(any);
#endif
    osal_critical_exit(&rtc_spinlock);
}

bool ll_lp_io_in_use(int gpio)
{
    return s_lp_users[rtc_io_num_map[gpio]] != 0;
}

void ll_lp_io_clock(int gpio, bool on)
{
    lp_io_users(gpio, on ? 1 : -1);
}

void ll_lp_io_clock_force_off(int gpio)
{
    lp_io_users(gpio, 0);
}

/* ESP-IDF's names, which its own GPIO driver takes in a comparison build. */
void __wrap_io_mux_enable_lp_io_clock(int gpio, bool on) { ll_lp_io_clock(gpio, on); }
void __wrap_io_mux_force_disable_lp_io_clock(int gpio)   { ll_lp_io_clock_force_off(gpio); }

#else

bool ll_lp_io_in_use(int gpio)
{
    (void)gpio;
    return true;
}

#endif

bool __wrap_io_mux_is_lp_io_in_use(int gpio) { return ll_lp_io_in_use(gpio); }
