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
 * s_lock, which the interrupt service's mask takes too, and so do the ESP-IDF functions left in the
 * image, whose GPIO calls end here (hal_gpio_names.c). The RTC pad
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
#include "esp_sleep.h"
#include "hal/gpio_ll.h"
#include "hal/gpio_types.h"
#include "soc/gpio_num.h"
#include "soc/gpio_sig_map.h"
#include "soc/gpio_struct.h"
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
#define PIN_BIT(g)     (1ULL << (g))

static const char *TAG = "duneos/hal_gpio";
static const char *DRV_TAG = "gpio";

typedef struct {
    duneos_gpio_isr_t fn;
    void             *arg;
} isr_entry_t;

/* The whole interrupt service is one heap block, so a board that requests no GPIO interrupt holds
 * a lock and a pointer. ESP32 only: the status and enable registers are per core, and the core is
 * the one that took the interrupt. */
typedef struct {
    isr_entry_t tab[GPIO_NUM_MAX];
#if defined(CONFIG_IDF_TARGET_ESP32)
    uint32_t    core;
#endif
} svc_t;

#define SVC_BUSY ((svc_t *)1)
/* Allocating the line takes microseconds; the wait is a bound on a builder that died, measured on
 * the HAL clock and slept in steps of more than one tick at any tick rate of 100 Hz or more. */
#define SVC_WAIT_MS 1000
#define SVC_POLL_MS 20

/* One object, so the linker pads one .data section and not a .data and a .bss one: 16 B of the
 * resident RAM on the S3 boards. */
static struct {
    osal_spinlock_t lock;
    svc_t *volatile svc;
} s_gpio = { OSAL_SPINLOCK_INIT, NULL };
#define s_lock (s_gpio.lock)
#define s_svc  (s_gpio.svc)

#define PIN_LOCK()   osal_critical_enter(&s_lock)
#define PIN_UNLOCK() osal_critical_exit(&s_lock)

/* ESP-IDF's code masks a pad's interrupt from its handler too. */
void hal_gpio_lock(void)   { osal_critical_enter_safe(&s_lock); }
void hal_gpio_unlock(void) { osal_critical_exit_safe(&s_lock); }

/* Not inlined: the range test is a chip-specific expression, repeated in every caller otherwise. */
static __attribute__((noinline)) bool pin_valid(int g)        { return GPIO_IS_VALID_GPIO(g); }
static __attribute__((noinline)) bool pin_valid_output(int g) { return GPIO_IS_VALID_OUTPUT_GPIO(g); }

static inline svc_t *svc(void)
{
    svc_t *p = s_svc;
    return p == SVC_BUSY ? NULL : p;
}

static inline uint32_t svc_core(const svc_t *p)
{
#if defined(CONFIG_IDF_TARGET_ESP32)
    return p ? p->core : 0;
#else
    (void)p;
    return 0;
#endif
}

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
    ll_pad_pullup_dis(GPIO_HW, g);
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

static __attribute__((noinline)) void pulls_config(int g, bool up, bool down)
{
    if (up)   pullup_en(g);   else pullup_dis(g);
    if (down) pulldown_en(g); else pulldown_dis(g);
}

/* gpio_set_pull_mode() order: the resistor that goes off is written first. */
static __attribute__((noinline)) void pulls_mode(int g, duneos_gpio_pull_t pull)
{
    switch (pull) {
    case DUNEOS_GPIO_PULL_NONE:   pulldown_dis(g); pullup_dis(g); break;
    case DUNEOS_GPIO_PULL_UP:     pulldown_dis(g); pullup_en(g);  break;
    case DUNEOS_GPIO_PULL_DOWN:   pulldown_en(g);  pullup_dis(g); break;
    case DUNEOS_GPIO_PULL_UPDOWN: pulldown_en(g);  pullup_en(g);  break;
    }
}

/* --- pad direction ---------------------------------------------------------------------- */

static void output_enable(int g)
{
    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);
    gpio_ll_output_enable(GPIO_HW, g);
    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
}

static void output_disable(int g)
{
    gpio_ll_output_disable(GPIO_HW, g);
    gpio_ll_set_output_enable_ctrl(GPIO_HW, g, false, false);
    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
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
    pin_intr_enable_on_core(g, svc_core(svc()));
}

/* --- gpio_config() for one pad ---------------------------------------------------------- */

static void pad_mode(int g, unsigned mode)
{
    if (mode & GPIO_MODE_DEF_INPUT) gpio_ll_input_enable(GPIO_HW, g);
    else                            gpio_ll_input_disable(GPIO_HW, g);

    if (mode & GPIO_MODE_DEF_OD) gpio_ll_od_enable(GPIO_HW, g);
    else                         gpio_ll_od_disable(GPIO_HW, g);

    if (mode & GPIO_MODE_DEF_OUTPUT) output_enable(g);
    else                             output_disable(g);
}

static int config_pin(int g, unsigned mode, bool pull_up, bool pull_down, gpio_int_type_t intr)
{
    const bool output = mode & GPIO_MODE_DEF_OUTPUT;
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

    pad_mode(g, mode);
    pulls_config(g, pull_up, pull_down);

    gpio_ll_set_intr_type(GPIO_HW, g, intr);
    if (intr != GPIO_INTR_DISABLE) pin_intr_enable(g);
    else                           pin_intr_disable(g);

#if SOC_GPIO_SUPPORT_PIN_HYS_FILTER
    gpio_ll_pin_input_hysteresis_disable(GPIO_HW, g);
#endif

    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    PIN_UNLOCK();
    return 0;
}

/* --- the interrupt service -------------------------------------------------------------- */

/* The type is read back from the pad, not remembered: ESP-IDF code that configures its own pad
 * (esp_hosted) sets it through the driver, and an edge cleared after its handler can be lost. */
static inline bool pad_is_edge(int g)
{
    const unsigned type = GPIO_HW->pin[g].int_type;
    return type >= GPIO_INTR_POSEDGE && type <= GPIO_INTR_ANYEDGE;
}

static void IRAM_ATTR isr_loop(svc_t *sv, uint32_t status, int first)
{
    while (status) {
        const int nbit = __builtin_ffs((int)status) - 1;
        status &= ~(1u << nbit);
        const int g = first + nbit;

        const bool edge = pad_is_edge(g);
        if (edge)
            status_clear(g);
        if (sv->tab[g].fn)
            sv->tab[g].fn(sv->tab[g].arg);
        if (!edge)
            status_clear(g);
    }
}

/* The table is the argument, not the published pointer: the line is live from the allocation on,
 * and an interrupt that arrives before the publication must still find a table to clear its
 * status against, or it re-enters for ever. */
static void IRAM_ATTR gpio_isr(void *arg)
{
    svc_t *sv = arg;
    const uint32_t core = svc_core(sv);
    uint32_t status = 0;
    gpio_ll_get_intr_status(GPIO_HW, core, &status);
    isr_loop(sv, status, 0);
#if SOC_GPIO_PIN_COUNT > 32
    status = 0;
    gpio_ll_get_intr_status_high(GPIO_HW, core, &status);
    isr_loop(sv, status, 32);
#endif
}

/* The one owner of the GPIO interrupt. ESP-IDF's service allocates a non-shared line on the same
 * source on every chip of this layer (no GPIO_CAPS INTR_SHARED), and a second allocation of one
 * source takes the line from the first: the install below is the only one. The caller that finds
 * the service half-built waits for it; s_svc is published only once the line is allocated, so no
 * one sees a table whose interrupt failed. */
static int service_ensure(void)
{
    PIN_LOCK();
    svc_t *p = s_svc;
    if (!p) s_svc = SVC_BUSY;
    PIN_UNLOCK();

    if (p == SVC_BUSY) {
        const uint32_t t0 = osal_uptime_ms();
        while (s_svc == SVC_BUSY) {
            if (osal_uptime_ms() - t0 > SVC_WAIT_MS) {
                klog_e(TAG, "GPIO interrupt: the service was not ready after %d ms", SVC_WAIT_MS);
                return -ETIMEDOUT;
            }
            osal_delay_ms(SVC_POLL_MS);
        }
        return s_svc ? 0 : -EIO;
    }
    if (p)
        return 0;

    svc_t *sv = osal_mem_calloc(1, sizeof(*sv), OSAL_MEM_INTERNAL);
    esp_err_t err = ESP_ERR_NO_MEM;
    if (sv) {
#if defined(CONFIG_IDF_TARGET_ESP32)
        sv->core = (uint32_t)osal_core_id();
#endif
        err = ll_intr_alloc(GPIO_LL_INTR_SOURCE0, 0, gpio_isr, sv, NULL);
    }
    PIN_LOCK();
    s_svc = err == ESP_OK ? sv : NULL;
    PIN_UNLOCK();
    if (err != ESP_OK) {
        klog_e(TAG, "GPIO interrupt: %s", esp_err_to_name(err));
        osal_mem_free(sv);
        return sv ? -EIO : -ENOMEM;
    }
    return 0;
}

static void handler_set(int g, duneos_gpio_isr_t fn, void *arg)
{
    svc_t *sv = svc();
    PIN_LOCK();
    pin_intr_disable(g);
    sv->tab[g].fn = fn;
    sv->tab[g].arg = arg;
    pin_intr_enable_on_core(g, svc_core(sv));
    PIN_UNLOCK();
}

static void handler_clear(int g)
{
    svc_t *sv = svc();
    if (!sv) return;
    PIN_LOCK();
    pin_intr_disable(g);
    sv->tab[g].fn = NULL;
    sv->tab[g].arg = NULL;
    PIN_UNLOCK();
}

/* ESP-IDF code in the image that still uses the driver's interrupt service (esp_hosted, SDSPI's
 * SDIO slot, TinyUSB's VBUS monitor) lands on this table instead: arch.cmake links the three
 * references here (--wrap). Two services cannot coexist: the second allocation of the GPIO source
 * takes the line from the first. */
esp_err_t __wrap_gpio_install_isr_service(int intr_alloc_flags)
{
    (void)intr_alloc_flags;
    return service_ensure() == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t __wrap_gpio_isr_handler_add(int gpio_num, duneos_gpio_isr_t fn, void *arg)
{
    if (!pin_valid(gpio_num) || !fn) return ESP_ERR_INVALID_ARG;
    if (service_ensure() != 0) return ESP_ERR_INVALID_STATE;
    handler_set(gpio_num, fn, arg);
    return ESP_OK;
}

esp_err_t __wrap_gpio_isr_handler_remove(int gpio_num)
{
    if (!pin_valid(gpio_num)) return ESP_ERR_INVALID_ARG;
    handler_clear(gpio_num);
    return ESP_OK;
}

/* --- for hal_gpio_names.c --------------------------------------------------------------- */

int hal_gpio_config_pin(int g, unsigned mode, bool pull_up, bool pull_down, unsigned intr)
{
    return config_pin(g, mode, pull_up, pull_down, (gpio_int_type_t)intr);
}

/* gpio_reset_pin() */
void hal_gpio_park(int g)
{
    PIN_LOCK();
    pin_intr_disable(g);
    pullup_en(g);
    pulldown_dis(g);
    gpio_ll_input_disable(GPIO_HW, g);
    output_disable(g);
    if (rtc_pad(g)) rtc_deinit(g);
    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    PIN_UNLOCK();
    (void)esp_gpio_revoke(PIN_BIT(g));
}

void hal_gpio_mode(int g, unsigned mode)    { pad_mode(g, mode); }
void hal_gpio_output_off(int g)             { output_disable(g); }
void hal_gpio_pullup(int g, bool on)        { if (on) pullup_en(g); else pullup_dis(g); }
void hal_gpio_pulldown(int g, bool on)      { if (on) pulldown_en(g); else pulldown_dis(g); }
void hal_gpio_intr(int g, bool on)          { if (on) pin_intr_enable(g); else gpio_ll_intr_disable(GPIO_HW, g); }

/* --- hal_gpio.h ------------------------------------------------------------------------- */

int duneos_hal_gpio_count(void)
{
    return GPIO_NUM_MAX;
}

int duneos_hal_gpio_set_dir(int gpio_num, duneos_gpio_dir_t dir)
{
    const bool out = dir == DUNEOS_GPIO_DIR_OUTPUT;
    if (duneos_hal_usb_pin_bus(gpio_num)) { errno = EBUSY; return -1; }
    if (config_pin(gpio_num, out ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT, false, false, GPIO_INTR_DISABLE) != 0) {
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
    if (duneos_hal_usb_pin_bus(gpio_num)) { errno = EBUSY; return -1; }
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }

    PIN_LOCK();
    pulls_mode(gpio_num, pull);
    PIN_UNLOCK();
    return 0;
}

int duneos_hal_gpio_release(int gpio_num, duneos_gpio_pull_t pull)
{
    if (pull != DUNEOS_GPIO_PULL_NONE && pull != DUNEOS_GPIO_PULL_UP &&
        pull != DUNEOS_GPIO_PULL_DOWN) {
        errno = EINVAL; return -1;
    }
    if (duneos_hal_usb_pin_bus(gpio_num)) { errno = EBUSY; return -1; }
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }
    const int g = gpio_num;

    /* gpio_reset_pin() selects the GPIO function but leaves a peripheral's output
     * signal wired through the matrix, so a UART TX would keep driving the pad. The ROM's
     * esp_rom_gpio_connect_out_signal() would do it too, but it also writes GPIO_ENABLE_W1TS and
     * so drives the latch until the output is disabled again: the matrix is rewired here, with
     * the output already off, and no write sets the enable bit. */
    PIN_LOCK();
    pin_intr_disable(g);
    pullup_en(g);
    pulldown_dis(g);
    gpio_ll_input_disable(GPIO_HW, g);
    output_disable(g);
    gpio_ll_set_output_signal_matrix_source(GPIO_HW, g, SIG_GPIO_OUT_IDX, false);
    if (rtc_pad(g)) rtc_deinit(g);
    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    PIN_UNLOCK();
    (void)esp_gpio_revoke(PIN_BIT(g));

    if (config_pin(g, GPIO_MODE_INPUT, pull == DUNEOS_GPIO_PULL_UP, pull == DUNEOS_GPIO_PULL_DOWN,
                   GPIO_INTR_DISABLE) != 0) {
        errno = EINVAL; return -1;
    }
    return 0;
}

int hal_gpio_analog(int g)
{
    if (!pin_valid(g)) return -EINVAL;
    PIN_LOCK();
    gpio_ll_input_disable(GPIO_HW, g);
    output_disable(g);
    pulls_config(g, false, false);
    ll_pad_func_sel(GPIO_HW, g, PIN_FUNC_GPIO);
    if (rtc_pad(g)) rtc_deinit(g);
    PIN_UNLOCK();
    return 0;
}

int duneos_hal_gpio_revoke(int gpio_num)
{
    if (!pin_valid(gpio_num)) { errno = EINVAL; return -1; }
    (void)esp_gpio_revoke(PIN_BIT(gpio_num));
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
        gpio_ll_set_intr_type(GPIO_HW, gpio_num, GPIO_INTR_DISABLE);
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

    if (duneos_hal_usb_pin_bus(gpio_num)) { errno = EBUSY; return -1; }
    if (service_ensure() != 0) { errno = EIO; return -1; }
    if (config_pin(gpio_num, GPIO_MODE_INPUT, false, false, type) != 0) { errno = EINVAL; return -1; }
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
    gpio_ll_set_intr_type(GPIO_HW, g, level);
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
