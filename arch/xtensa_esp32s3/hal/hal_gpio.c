/*
 * GPIO HAL backend on the GPIO low-level layer (hal/gpio_ll.h, hal/rtc_io_ll.h), not on ESP-IDF's
 * esp_driver_gpio (ADR 085, HAL-LL-01 stage LL-7). The driver takes FreeRTOS spinlocks, which an OS
 * that leaves FreeRTOS cannot.
 *
 * Every function repeats, in the same order, the register writes the driver's gpio_config(),
 * gpio_set_pull_mode(), gpio_reset_pin() and gpio_wakeup_*() made through the same LL functions, so
 * a pad is never driven or released at a moment it was not before.
 *
 * Registers of the GPIO block are written without a read when ESP-IDF's LL has a write-one-to-set
 * or write-one-to-clear form (output level, output enable, interrupt status). The others have none
 * and are read-modify-write: GPIO_PINn (interrupt type and enable, wake-up, open drain), IO_MUX_n
 * (function, pulls, input enable), FUNC_OUT_SEL_CFG_n (the matrix source). They are written under
 * s_lock, which the interrupt service's mask takes too. ESP-IDF's own spinlock is private to its
 * driver and cannot be shared: ESP-IDF code in the image that configures the same pad at the same
 * moment is the one race this does not exclude, as it was not excluded before. The RTC pad
 * registers hold the pad's hold bit beside its mux, so they are written under rtc_spinlock, the
 * lock ESP-IDF's rtc_io.c takes. The hold bits themselves are never written.
 */
#include "sdkconfig.h"

#include "duneos/hal_gpio.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "hal_gpio_priv.h"

#include "ll_idf.h"

#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"
#include "esp_sleep.h"
#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "soc/gpio_num.h"
#include "soc/gpio_sig_map.h"
#include "soc/interrupts.h"
#include "soc/io_mux_reg.h"
#include "soc/soc_caps.h"
#if SOC_RTCIO_PIN_COUNT > 0
#include "hal/rtc_io_ll.h"
#include "hal/rtc_io_periph.h"
#endif

#include <errno.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>

#if SOC_GPIO_SUPPORT_PIN_HYS_CTRL_BY_EFUSE
#error "A chip whose pad hysteresis follows the efuse by default is not modelled here: re-read gpio_config() and add it"
#endif

/* ESP32 only: the pull resistors of an RTC pad are RTC registers (gpio.c GPIO_RTCIO_ARE_INDEPENDENT) */
#if defined(CONFIG_IDF_TARGET_ESP32)
#define PULLS_ON_RTC_REGS 1
#else
#define PULLS_ON_RTC_REGS 0
#endif

#define GPIO_HW        GPIO_LL_GET_HW(0)
#define CORE_UNSET     3u
#define PIN_BIT(g)     (1ULL << (g))

static const char *TAG = "duneos/hal_gpio";
static const char *DRV_TAG = "gpio";

typedef struct {
    duneos_gpio_isr_t fn;
    void             *arg;
} isr_entry_t;

static osal_spinlock_t s_lock = OSAL_SPINLOCK_INIT;

static isr_entry_t *volatile s_tab;
static intr_handle_t         s_handle;
static uint32_t              s_core = CORE_UNSET;
/* Pads whose status bit is cleared before their handler runs: edges. A level interrupt is cleared
 * after, and stays set while the line is active. */
static uint64_t              s_edge_mask;

#define PIN_LOCK()   osal_critical_enter(&s_lock)
#define PIN_UNLOCK() osal_critical_exit(&s_lock)

static inline bool pin_valid(int g)        { return GPIO_IS_VALID_GPIO(g); }
static inline bool pin_valid_output(int g) { return GPIO_IS_VALID_OUTPUT_GPIO(g); }

#if SOC_RTCIO_PIN_COUNT > 0
static inline bool rtc_pad(int g) { return rtc_io_num_map[g] >= 0; }
#else
static inline bool rtc_pad(int g) { (void)g; return false; }
#endif

/* --- pad pulls (gpio_pullup_en and its three siblings) ---------------------------------- */

static void pullup_en(int g)
{
    if (!pin_valid_output(g)) return;
#if PULLS_ON_RTC_REGS
    if (rtc_pad(g)) {
        LL_RTC_ENTER();
        rtcio_ll_pullup_enable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
        return;
    }
#endif
    gpio_ll_pullup_en(GPIO_HW, g);
}

static void pullup_dis(int g)
{
    if (!pin_valid(g)) return;
#if PULLS_ON_RTC_REGS
    if (rtc_pad(g)) {
        LL_RTC_ENTER();
        rtcio_ll_pullup_disable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
        return;
    }
#endif
    gpio_ll_pullup_dis(GPIO_HW, g);
}

static void pulldown_en(int g)
{
    if (!pin_valid_output(g)) return;
#if PULLS_ON_RTC_REGS
    if (rtc_pad(g)) {
        LL_RTC_ENTER();
        rtcio_ll_pulldown_enable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
        return;
    }
#endif
    gpio_ll_pulldown_en(GPIO_HW, g);
}

static void pulldown_dis(int g)
{
    if (!pin_valid(g)) return;
#if PULLS_ON_RTC_REGS
    if (rtc_pad(g)) {
        LL_RTC_ENTER();
        rtcio_ll_pulldown_disable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
        return;
    }
#endif
    gpio_ll_pulldown_dis(GPIO_HW, g);
}

/* --- pad direction ---------------------------------------------------------------------- */

static void output_enable(int g)
{
    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);
    gpio_ll_output_enable(GPIO_HW, g);
    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
}

static void output_disable(int g)
{
    gpio_ll_output_disable(GPIO_HW, g);
    gpio_ll_set_output_enable_ctrl(GPIO_HW, g, false, false);
    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
}

/* gpio_config() hands a pad that belongs to the RTC domain over to the digital GPIO block. Only
 * the pad's mux is cleared unless ESP-IDF has the pad's LP_IO in use; the hold bit is not touched. */
static void rtc_deinit(int g)
{
#if SOC_RTCIO_PIN_COUNT > 0
    const int num = rtc_io_num_map[g];
    LL_RTC_ENTER();
    rtcio_ll_function_select(num, RTCIO_LL_FUNC_DIGITAL);
    if (ll_lp_io_in_use(g)) {
#if SOC_RTCIO_INPUT_OUTPUT_SUPPORTED
        rtcio_ll_output_mode_set(num, RTCIO_LL_OUTPUT_NORMAL);
        rtcio_ll_output_disable(num);
        rtcio_ll_input_disable(num);
        rtcio_ll_pullup_disable(num);
        rtcio_ll_pulldown_disable(num);
#endif
#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
        ll_lp_io_clock_force_off(g);
#endif
    }
    LL_RTC_EXIT();
#else
    (void)g;
#endif
}

/* --- pad interrupt ---------------------------------------------------------------------- */

static inline __attribute__((always_inline)) void status_clear(int g)
{
    if (g < 32)
        gpio_ll_clear_intr_status(GPIO_HW, 1u << g);
#if SOC_GPIO_PIN_COUNT > 32
    else
        gpio_ll_clear_intr_status_high(GPIO_HW, 1u << (g - 32));
#endif
}

static void pin_intr_disable(int g)
{
    gpio_ll_intr_disable(GPIO_HW, g);
    status_clear(g);
}

static void pin_intr_enable_on_core(int g, uint32_t core)
{
    status_clear(g);
    gpio_ll_intr_enable_on_core(GPIO_HW, core, g);
}

static void pin_intr_enable(int g)
{
    if (s_core == CORE_UNSET)
        s_core = (uint32_t)osal_core_id();
    pin_intr_enable_on_core(g, s_core);
}

static void pin_intr_type(int g, gpio_int_type_t type)
{
    gpio_ll_set_intr_type(GPIO_HW, g, type);
    if (type == GPIO_INTR_POSEDGE || type == GPIO_INTR_NEGEDGE || type == GPIO_INTR_ANYEDGE)
        s_edge_mask |= PIN_BIT(g);
    else
        s_edge_mask &= ~PIN_BIT(g);
}

/* --- gpio_config() for one pad ---------------------------------------------------------- */

static int config_pin(int g, bool input, bool output, bool pull_up, bool pull_down,
                      gpio_int_type_t intr)
{
    if (!pin_valid(g) || (output && !pin_valid_output(g)))
        return -EINVAL;

    /* The driver only warns about a pad another driver reserved, and so does this. */
    const uint64_t bit = PIN_BIT(g);
    const bool in_on = gpio_ll_input_is_enabled(GPIO_HW, g);
    bool conflict = esp_gpio_is_reserved(bit) && in_on;
    if (output) {
        if (esp_gpio_reserve(bit) & bit) conflict = true;
    } else if (esp_gpio_is_reserved(bit) && !in_on) {
        conflict = true;
    }
    if (conflict)
        ESP_LOGW(DRV_TAG, "conflict found for GPIO[%" PRIu32 "]", (uint32_t)g);

    PIN_LOCK();
    if (rtc_pad(g)) rtc_deinit(g);

    if (input) gpio_ll_input_enable(GPIO_HW, g);
    else       gpio_ll_input_disable(GPIO_HW, g);

    gpio_ll_od_disable(GPIO_HW, g);

    if (output) output_enable(g);
    else        output_disable(g);

    if (pull_up)   pullup_en(g);   else pullup_dis(g);
    if (pull_down) pulldown_en(g); else pulldown_dis(g);

    pin_intr_type(g, intr);
    if (intr != GPIO_INTR_DISABLE) pin_intr_enable(g);
    else                           pin_intr_disable(g);

#if SOC_GPIO_SUPPORT_PIN_HYS_FILTER
    gpio_ll_pin_input_hysteresis_disable(GPIO_HW, g);
#endif

    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    PIN_UNLOCK();
    return 0;
}

/* --- the interrupt service -------------------------------------------------------------- */

static void IRAM_ATTR isr_loop(isr_entry_t *tab, uint32_t status, int first)
{
    while (status) {
        const int nbit = __builtin_ffs((int)status) - 1;
        status &= ~(1u << nbit);
        const int g = first + nbit;

        bool cleared = false;
        if (PIN_BIT(g) & s_edge_mask) {
            cleared = true;
            status_clear(g);
        }
        if (tab[g].fn)
            tab[g].fn(tab[g].arg);
        if (!cleared)
            status_clear(g);
    }
}

static void IRAM_ATTR gpio_isr(void *arg)
{
    (void)arg;
    isr_entry_t *tab = s_tab;
    if (!tab) return;

    uint32_t status = 0;
    gpio_ll_get_intr_status(GPIO_HW, s_core, &status);
    if (status) isr_loop(tab, status, 0);
#if SOC_GPIO_PIN_COUNT > 32
    status = 0;
    gpio_ll_get_intr_status_high(GPIO_HW, s_core, &status);
    if (status) isr_loop(tab, status, 32);
#endif
}

/* The one owner of the GPIO interrupt. ESP-IDF's service allocates a non-shared line on the same
 * source on every chip of this layer (no GPIO_CAPS INTR_SHARED), and a second allocation of one
 * source takes the line from the first: __wrap_gpio_install_isr_service below keeps it out. */
static int service_ensure(void)
{
    if (s_tab)
        return 0;

    isr_entry_t *tab = osal_mem_calloc(GPIO_NUM_MAX, sizeof(*tab), OSAL_MEM_INTERNAL);
    if (!tab) {
        klog_e(TAG, "GPIO interrupt: no memory for the handler table");
        return -ENOMEM;
    }

    bool mine = false;
    PIN_LOCK();
    if (!s_tab) {
        s_tab = tab;
        if (s_core == CORE_UNSET)
            s_core = (uint32_t)osal_core_id();
        mine = true;
    }
    PIN_UNLOCK();
    if (!mine) {
        osal_mem_free(tab);
        return 0;
    }

    esp_err_t err = ll_intr_alloc(GPIO_LL_INTR_SOURCE0, 0, gpio_isr, NULL, &s_handle);
    if (err != ESP_OK) {
        klog_e(TAG, "GPIO interrupt: %s", esp_err_to_name(err));
        PIN_LOCK();
        s_tab = NULL;
        PIN_UNLOCK();
        osal_mem_free(tab);
        return -EIO;
    }
    return 0;
}

static void handler_set(int g, duneos_gpio_isr_t fn, void *arg)
{
    PIN_LOCK();
    pin_intr_disable(g);
    s_tab[g].fn = fn;
    s_tab[g].arg = arg;
    pin_intr_enable_on_core(g, s_core);
    PIN_UNLOCK();
}

static void handler_clear(int g)
{
    if (!s_tab) return;
    PIN_LOCK();
    pin_intr_disable(g);
    s_tab[g].fn = NULL;
    s_tab[g].arg = NULL;
    PIN_UNLOCK();
}

/* ESP-IDF code in the image that installs its own service would take the GPIO interrupt line from
 * this file without a sound. The reference is sent here instead (arch.cmake, --wrap): the caller's
 * gpio_isr_handler_add() then fails loudly with ESP_ERR_INVALID_STATE. */
esp_err_t __wrap_gpio_install_isr_service(int intr_alloc_flags)
{
    (void)intr_alloc_flags;
    klog_e(TAG, "ESP-IDF's GPIO ISR service refused: DuneOS owns the GPIO interrupt");
    return ESP_ERR_INVALID_STATE;
}

/* --- hal_gpio.h ------------------------------------------------------------------------- */

int duneos_hal_gpio_count(void)
{
    return GPIO_NUM_MAX;
}

int duneos_hal_gpio_set_dir(int gpio_num, duneos_gpio_dir_t dir)
{
    const bool out = dir == DUNEOS_GPIO_DIR_OUTPUT;
    if (config_pin(gpio_num, !out, out, false, false, GPIO_INTR_DISABLE) != 0) {
        errno = EINVAL; return -1;
    }
    return 0;
}

int duneos_hal_gpio_set_pull(int gpio_num, duneos_gpio_pull_t pull)
{
    if (pull != DUNEOS_GPIO_PULL_NONE && pull != DUNEOS_GPIO_PULL_UP &&
        pull != DUNEOS_GPIO_PULL_DOWN && pull != DUNEOS_GPIO_PULL_UPDOWN) {
        errno = EINVAL; return -1;
    }
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }

    PIN_LOCK();
    switch (pull) {
    case DUNEOS_GPIO_PULL_NONE:   pulldown_dis(gpio_num); pullup_dis(gpio_num); break;
    case DUNEOS_GPIO_PULL_UP:     pulldown_dis(gpio_num); pullup_en(gpio_num);  break;
    case DUNEOS_GPIO_PULL_DOWN:   pulldown_en(gpio_num);  pullup_dis(gpio_num); break;
    case DUNEOS_GPIO_PULL_UPDOWN: pulldown_en(gpio_num);  pullup_en(gpio_num);  break;
    }
    PIN_UNLOCK();
    return 0;
}

int duneos_hal_gpio_release(int gpio_num, duneos_gpio_pull_t pull)
{
    if (pull != DUNEOS_GPIO_PULL_NONE && pull != DUNEOS_GPIO_PULL_UP &&
        pull != DUNEOS_GPIO_PULL_DOWN) {
        errno = EINVAL; return -1;
    }
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }
    const int g = gpio_num;

    /* gpio_reset_pin() selects the GPIO function but leaves a peripheral's output
     * signal wired through the matrix, so a UART TX would keep driving the pad. */
    PIN_LOCK();
    pin_intr_disable(g);
    pullup_en(g);
    pulldown_dis(g);
    gpio_ll_input_disable(GPIO_HW, g);
    output_disable(g);
    if (rtc_pad(g)) rtc_deinit(g);
    gpio_ll_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    PIN_UNLOCK();
    (void)esp_gpio_revoke(PIN_BIT(g));

    PIN_LOCK();
    esp_rom_gpio_connect_out_signal((uint32_t)g, SIG_GPIO_OUT_IDX, false, false);
    PIN_UNLOCK();

    if (config_pin(g, true, false, pull == DUNEOS_GPIO_PULL_UP, pull == DUNEOS_GPIO_PULL_DOWN,
                   GPIO_INTR_DISABLE) != 0) {
        errno = EINVAL; return -1;
    }
    return 0;
}

int duneos_hal_gpio_get_level(int gpio_num)
{
    if (gpio_num < 0 || gpio_num >= GPIO_PIN_COUNT) { errno = EINVAL; return -1; }
    return gpio_ll_get_level(GPIO_HW, gpio_num);
}

int duneos_hal_gpio_set_level(int gpio_num, int value)
{
    if (!pin_valid_output(gpio_num)) { errno = EINVAL; return -1; }
    gpio_ll_set_level(GPIO_HW, gpio_num, (uint32_t)value);
    return 0;
}

int duneos_hal_gpio_set_intr(int gpio_num, duneos_gpio_intr_type_t intr_type,
                             duneos_gpio_isr_t isr, void *arg)
{
    if (intr_type == DUNEOS_GPIO_INTR_DISABLE) {
        if (!pin_valid(gpio_num)) return 0;
        handler_clear(gpio_num);
        PIN_LOCK();
        pin_intr_type(gpio_num, GPIO_INTR_DISABLE);
        PIN_UNLOCK();
        return 0;
    }

    gpio_int_type_t type;
    switch (intr_type) {
    case DUNEOS_GPIO_INTR_POSEDGE:    type = GPIO_INTR_POSEDGE;    break;
    case DUNEOS_GPIO_INTR_NEGEDGE:    type = GPIO_INTR_NEGEDGE;    break;
    case DUNEOS_GPIO_INTR_ANYEDGE:    type = GPIO_INTR_ANYEDGE;    break;
    case DUNEOS_GPIO_INTR_LOW_LEVEL:  type = GPIO_INTR_LOW_LEVEL;  break;
    case DUNEOS_GPIO_INTR_HIGH_LEVEL: type = GPIO_INTR_HIGH_LEVEL; break;
    default: errno = EINVAL; return -1;
    }

    if (service_ensure() != 0) { errno = EIO; return -1; }
    if (config_pin(gpio_num, true, false, false, false, type) != 0) { errno = EINVAL; return -1; }
    handler_set(gpio_num, isr, arg);
    return 0;
}

/* --- level wake-up ---------------------------------------------------------------------- */

static int wakeup_enable(int g, gpio_int_type_t level)
{
    if (!pin_valid(g)) return -EINVAL;
#if SOC_RTCIO_WAKE_SUPPORTED
    if (rtc_pad(g)) {
#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
        ll_lp_io_clock(g, true);
#endif
        LL_RTC_ENTER();
        rtcio_ll_wakeup_enable(rtc_io_num_map[g], level);
        LL_RTC_EXIT();
    }
#endif
    PIN_LOCK();
    pin_intr_type(g, level);
    gpio_ll_wakeup_enable(GPIO_HW, g);
#if CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND || CONFIG_PM_SLP_DISABLE_GPIO
    gpio_ll_sleep_sel_dis(GPIO_HW, g);
#endif
    PIN_UNLOCK();
    return 0;
}

static int wakeup_disable(int g)
{
    if (!pin_valid(g)) return -EINVAL;
#if SOC_RTCIO_WAKE_SUPPORTED
    if (rtc_pad(g)) {
        LL_RTC_ENTER();
        rtcio_ll_wakeup_disable(rtc_io_num_map[g]);
        LL_RTC_EXIT();
#if SOC_LP_IO_CLOCK_IS_INDEPENDENT
        ll_lp_io_clock(g, false);
#endif
    }
#endif
    PIN_LOCK();
    gpio_ll_wakeup_disable(GPIO_HW, g);
#if CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND || CONFIG_PM_SLP_DISABLE_GPIO
    gpio_ll_sleep_sel_en(GPIO_HW, g);
#endif
    PIN_UNLOCK();
    return 0;
}

int hal_gpio_wakeup_enable(int gpio_num, int active_level)
{
    if (wakeup_enable(gpio_num, active_level ? GPIO_INTR_HIGH_LEVEL : GPIO_INTR_LOW_LEVEL) != 0) {
        errno = EINVAL; return -1;
    }
    return 0;
}

void hal_gpio_wakeup_disable(int gpio_num)
{
    (void)wakeup_disable(gpio_num);
}

int duneos_hal_gpio_wake_arm(int gpio_num, int active_level,
                             duneos_gpio_isr_t isr, void *arg)
{
    if (service_ensure() != 0) { errno = EIO; return -1; }
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }

    PIN_LOCK();
    pin_intr_disable(gpio_num);
    PIN_UNLOCK();
    if (hal_gpio_wakeup_enable(gpio_num, active_level) != 0)
        return -1;
    handler_set(gpio_num, isr, arg);
    if (esp_sleep_enable_gpio_wakeup() != ESP_OK) { errno = EIO; return -1; }
    return 0;
}

void duneos_hal_gpio_wake_mask(int gpio_num)
{
    if (!pin_valid(gpio_num)) return;
    osal_critical_enter_isr(&s_lock);
    pin_intr_disable(gpio_num);
    osal_critical_exit_isr(&s_lock);
}

int duneos_hal_gpio_wake_disarm(int gpio_num)
{
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }

    PIN_LOCK();
    pin_intr_disable(gpio_num);
    PIN_UNLOCK();
    handler_clear(gpio_num);
    if (wakeup_disable(gpio_num) != 0) { errno = EINVAL; return -1; }
    return 0;
}
