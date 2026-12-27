/*
 * Comparison probe of the interrupt lines, the clock gates, the analog bus and the RTC block's interrupt
 * (chosen at configure time, see arch.cmake): never in a shipped image. The two general timers of timer group
 * 0 and the RTC's alarm, which nothing else uses, are the sources; no pad is touched. The same file measures
 * ll_intr.c, ll_gates.c, ll_analog.c and ll_rtc_intr.c, and ESP-IDF's owners.
 */
#include "sdkconfig.h"

#include "duneos/driver_init.h"
#include "duneos/hal_flash.h"
#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/osal.h"

#include "ll_idf.h"

#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_private/regi2c_ctrl.h"
#include "hal/timer_ll.h"
#include "hal/timer_periph.h"
#if CONFIG_IDF_TARGET_ESP32
#include "soc/dport_access.h"
#include "soc/dport_reg.h"
#include "soc/sens_reg.h"
#elif CONFIG_IDF_TARGET_ESP32S3
#include "esp_private/sar_periph_ctrl.h"
#include "soc/regi2c_defs.h"
#include "soc/sens_reg.h"
#include "soc/syscon_reg.h"
#include "soc/system_reg.h"
#else
#include "soc/hp_sys_clkrst_reg.h"
#include "soc/lp_adc_reg.h"
#endif
#if SOC_LP_PERIPH_SHARE_INTERRUPT
#include "esp_private/rtc_ctrl.h"
#include "soc/rtc.h"
#include "soc/rtc_cntl_reg.h"
#endif
#if CONFIG_IDF_TARGET_ESP32P4
#include "soc/regi2c_cpll.h"
#define PLL_DIVIDER() REGI2C_READ(I2C_CPLL, I2C_CPLL_OC_DIV_7_0)
#else
#include "soc/regi2c_bbpll.h"
#define PLL_DIVIDER() REGI2C_READ(I2C_BBPLL, I2C_BBPLL_OC_DIV_7_0)
#endif

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

static const char *TAG = "duneos/chip_probe";

extern const char duneos_hal_chip_idf_marker __attribute__((weak));

#define GROUP          0
#define TICKS_PER_US   20u
#define TICKS_TO_NS(t) ((t) * (1000u / TICKS_PER_US))
#define FAST_US        100u
#define SLOW_US        170u
#define LATENCY_ALARMS 1000u
#define SPIN_US        400u         /* a handler long enough to be caught half way */
#define LEAVES         20
#define PASSES         2            /* the first one holds what is made once */
#define READS          200
#define READ_BYTES     4096u
#define GAP_SLACK_US   10u
#define STACK          4096u
#define SETTLE_MS      5u           /* the idle task frees what a task that ended had */
#define LATER_MS       6000u        /* the services are up, the radio too where there is one */

typedef struct {
    timg_dev_t       *hw;
    uint32_t          bit;
    uint8_t           num;
    uint32_t          spin_us;
    volatile uint32_t count, foreign;
    volatile bool     inside;
    uint32_t          low, high, sum;       /* from the alarm to the handler, in ticks */
    uint32_t          last_us, gap_us;      /* the longest time between two handlers */
} src_t;

static src_t DRAM_ATTR s_src[2];

static void IRAM_ATTR on_alarm(void *arg)
{
    src_t *t = arg;
    if (!(timer_ll_get_intr_status(t->hw) & t->bit)) {
        t->foreign++;
        return;
    }
    t->inside = true;
    timer_ll_trigger_soft_capture(t->hw, t->num);
    uint32_t late = (uint32_t)timer_ll_get_counter_value(t->hw, t->num);     /* the alarm set it to 0 */
    if (late < t->low) t->low = late;
    if (late > t->high) t->high = late;
    t->sum += late;
    uint32_t now = esp_cpu_get_cycle_count();
    if (t->count && now - t->last_us > t->gap_us) t->gap_us = now - t->last_us;
    t->last_us = now;
    timer_ll_clear_intr_status(t->hw, t->bit);
    timer_ll_enable_alarm(t->hw, t->num, true);
    if (t->spin_us) {
        while (esp_cpu_get_cycle_count() - now < t->spin_us * CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ) {
        }
    }
    t->count++;
    t->inside = false;
}

static void src_clear(src_t *t)
{
    t->count = t->foreign = t->high = t->sum = t->gap_us = 0;
    t->low = UINT32_MAX;
}

static void src_run(src_t *t, uint32_t period_us, bool on)
{
    timer_ll_enable_counter(t->hw, t->num, false);
    timer_ll_enable_intr(t->hw, t->bit, false);
    timer_ll_clear_intr_status(t->hw, t->bit);
    src_clear(t);
    if (!on)
        return;
    timer_ll_set_reload_value(t->hw, t->num, 0);
    timer_ll_trigger_soft_reload(t->hw, t->num);
    timer_ll_enable_auto_reload(t->hw, t->num, true);
    timer_ll_set_alarm_value(t->hw, t->num, period_us * TICKS_PER_US);
    timer_ll_enable_alarm(t->hw, t->num, true);
    timer_ll_enable_intr(t->hw, t->bit, true);
    timer_ll_enable_counter(t->hw, t->num, true);
}

static void src_open(src_t *t, uint8_t num)
{
    *t = (src_t){ .hw = TIMER_LL_GET_HW(GROUP), .num = num, .bit = TIMER_LL_EVENT_ALARM(num) };
    (void)ll_clk_src_enable(GPTIMER_CLK_SRC_DEFAULT);
    uint32_t hz = ll_clk_src_hz(GPTIMER_CLK_SRC_DEFAULT, false);
    LL_PERIPH_ATOMIC() {
        timer_ll_set_clock_source(GROUP, num, GPTIMER_CLK_SRC_DEFAULT);
        timer_ll_enable_clock(GROUP, num, true);
    }
    timer_ll_set_clock_prescale(t->hw, num, hz / (TICKS_PER_US * 1000000u));
    timer_ll_set_count_direction(t->hw, num, GPTIMER_COUNT_UP);
    src_run(t, 0, false);
}

static void src_close(src_t *t)
{
    src_run(t, 0, false);
    LL_PERIPH_ATOMIC() {
        timer_ll_enable_clock(GROUP, t->num, false);
    }
    ll_clk_src_disable(GPTIMER_CLK_SRC_DEFAULT);
}

static int src_take(src_t *t, int flags, intr_handle_t *h)
{
    return ll_intr_alloc(soc_timg_gptimer_signals[GROUP][t->num].irq_id, flags, on_alarm, t, h);
}

static uint32_t counted(src_t *t, uint32_t us)
{
    uint32_t before = t->count;
    duneos_hal_delay_us(us);
    return t->count - before;
}

static uint32_t internal_free(void)
{
    osal_mem_info_t m;
    osal_mem_info(OSAL_MEM_INTERNAL, &m);
    return (uint32_t)m.total_free;
}

/* The log is a ring that the services fill in seconds: the first pass prints only what fails, and every
 * failure is counted for the line that ends the last one. */
static bool s_last_pass;
static int  s_failed;

static bool to_print(bool ok)
{
    s_failed += !ok;
    return s_last_pass || !ok;
}

#define REPORT(good, fmt, ...) do {                                                   \
        const bool ok_ = (good);                                                      \
        if (to_print(ok_)) klog_i(TAG, fmt " %s", __VA_ARGS__, ok_ ? "ok" : "FAIL");  \
    } while (0)

/* ----- one line, one handler ----- */

static void probe_latency(void)
{
    src_t *t = &s_src[0];
    intr_handle_t h = NULL;
    uint32_t free0 = internal_free();
    int rc = src_take(t, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM, &h);
    uint32_t held = free0 - internal_free();
    if (rc) {
        REPORT(false, "one line: rc=%d", rc);
        return;
    }
    src_run(t, FAST_US, true);
    duneos_hal_delay_us(LATENCY_ALARMS * FAST_US + FAST_US / 2u);
    uint32_t n = t->count, low = t->low, high = t->high, mean = n ? t->sum / n : 0;
    src_run(t, 0, false);
    (void)ll_intr_free(h);
    bool ok = n + 2u >= LATENCY_ALARMS && n <= LATENCY_ALARMS + 1u;
    REPORT(ok, "one line: %u alarms of %u, handler after %u..%u ns, mean %u, %u B", (unsigned)n, LATENCY_ALARMS,
           (unsigned)TICKS_TO_NS(low), (unsigned)TICKS_TO_NS(high), (unsigned)TICKS_TO_NS(mean),
           (unsigned)held);
}

/* ----- one line, two handlers; and the calls from the other core ----- */

typedef struct {
    osal_sem_t    done;
    void        (*fn)(void *);
    void         *arg;
} remote_t;

static void remote_task(void *arg)
{
    remote_t *r = arg;
    r->fn(r->arg);
    (void)osal_sem_give(r->done);
    osal_task_delete(NULL);
}

static bool on_other_core(void (*fn)(void *), void *arg)
{
#if OSAL_NUM_CORES > 1
    remote_t r = { .fn = fn, .arg = arg, .done = osal_sem_create_binary() };
    if (!r.done)
        return false;
    const osal_task_config_t cfg = {
        .name = "intr_probe", .func = remote_task, .arg = &r, .stack_size = STACK, .priority = 5,
        .core_id = 1 - osal_core_id(),
    };
    bool ok = osal_task_create(&cfg, NULL) == 0 && osal_sem_take(r.done, OSAL_WAIT_FOREVER) == 0;
    osal_sem_destroy(r.done);
    return ok;
#else
    fn(arg);
    return true;
#endif
}

static void off(void *h) { (void)esp_intr_disable(h); }
static void on(void *h)  { (void)esp_intr_enable(h); }

static void probe_shared(void)
{
    src_t *a = &s_src[0], *b = &s_src[1];
    intr_handle_t ha = NULL, hb = NULL;
    const int flags = ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_IRAM;
    int rc = src_take(a, flags, &ha);
    if (!rc) rc = src_take(b, flags, &hb);
    if (rc) {
        REPORT(false, "shared: rc=%d", rc);
        return;
    }
    src_run(a, FAST_US, true);
    src_run(b, SLOW_US, true);
    const uint32_t window = 50000u;
    uint32_t na = counted(a, window);
    uint32_t nb = b->count;
    bool ok = na + 2u >= window / FAST_US && nb + 2u >= window / SLOW_US && a->foreign + b->foreign > 0;
    REPORT(ok, "shared: %u and %u alarms, not its own %u and %u times", (unsigned)na, (unsigned)nb,
           (unsigned)a->foreign, (unsigned)b->foreign);

    ok = on_other_core(off, hb);
    duneos_hal_delay_us(SLOW_US);
    uint32_t other = b->count;
    na = counted(a, window);
    other = b->count - other;
    ok = ok && other == 0 && na + 2u >= window / FAST_US;
    bool back = on_other_core(on, hb);
    nb = counted(b, window);
    ok = ok && back && nb + 2u >= window / SLOW_US;
    REPORT(ok, "off and on from the other core: the other handler %u alarms, this one %u then %u",
           (unsigned)na, (unsigned)other, (unsigned)nb);
    src_run(a, 0, false);
    src_run(b, 0, false);
    (void)ll_intr_free(hb);
    (void)ll_intr_free(ha);
}

/* ----- leaving while the handler runs on the other core ----- */

typedef struct {
    intr_handle_t h;
    src_t        *t;
    int           bad, caught;
    uint32_t      longest;
} leave_t;

static void leave_there(void *arg)
{
    leave_t *l = arg;
    int64_t limit = duneos_hal_monotonic_us() + 100000;
    while (!l->t->inside && duneos_hal_monotonic_us() < limit) {
    }
    l->caught += l->t->inside;
    int64_t t0 = duneos_hal_monotonic_us();
    int rc = ll_intr_free(l->h);
    uint32_t took = (uint32_t)(duneos_hal_monotonic_us() - t0);
    uint32_t count = l->t->count;
    bool     inside = l->t->inside;
    duneos_hal_delay_us(3u * SPIN_US);
    l->bad += rc != 0 || inside || l->t->count != count;
    if (took > l->longest) l->longest = took;
}

static void probe_leave(void)
{
    src_t *t = &s_src[1];
    leave_t l = { .t = t };
    int refused = 0;
    for (int i = 0; i < LEAVES; i++) {
        if (src_take(t, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM | (i % 2 ? ESP_INTR_FLAG_SHARED : 0), &l.h)) {
            refused++;
            continue;
        }
        t->spin_us = SPIN_US;
        src_run(t, 2u * SPIN_US, true);
        refused += !on_other_core(leave_there, &l);
        t->spin_us = 0;
        src_run(t, 0, false);
    }
    REPORT(l.bad == 0 && refused == 0,
           "free from the other core: %d times, %d inside the handler, %u us at most, %d wrong, %d refused",
           LEAVES, l.caught, (unsigned)l.longest, l.bad, refused);
}

/* ----- the flash cache off ----- */

static void probe_flash(void)
{
    src_t *a = &s_src[0], *b = &s_src[1];
    intr_handle_t ha = NULL, hb = NULL;
    duneos_hal_flash_t *flash = NULL;
    void *buf = osal_mem_alloc(READ_BYTES, OSAL_MEM_INTERNAL);
    int rc = duneos_hal_flash_open("sysbin", &flash);
    if (!rc) rc = src_take(a, ESP_INTR_FLAG_LEVEL1 | ESP_INTR_FLAG_IRAM, &ha);
    if (!rc) rc = src_take(b, ESP_INTR_FLAG_LEVEL1, &hb);
    if (rc || !buf) {
        REPORT(false, "flash: rc=%d", rc);
        goto out;
    }
    src_run(a, FAST_US, true);
    src_run(b, FAST_US, true);
    int64_t t0 = duneos_hal_monotonic_us();
    for (int i = 0; i < READS && !rc; i++)
        rc = duneos_hal_flash_read(flash, (uint32_t)i * READ_BYTES, buf, READ_BYTES);
    uint32_t us = (uint32_t)(duneos_hal_monotonic_us() - t0);
    uint32_t na = a->count, nb = b->count;
    uint32_t ga = a->gap_us / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, gb = b->gap_us / CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ;
    bool ok = rc == 0 && na + 3u >= us / FAST_US;
    REPORT(ok, "flash read %u us: in internal RAM %u alarms, longest gap %u us; in flash %u, %u us",
           (unsigned)us, (unsigned)na, (unsigned)ga, (unsigned)nb, (unsigned)gb);
out:
    src_run(a, 0, false);
    src_run(b, 0, false);
    if (hb) (void)ll_intr_free(hb);
    if (ha) (void)ll_intr_free(ha);
    osal_mem_free(buf);
}

static void probe_refusals(void)
{
    src_t *a = &s_src[0], *b = &s_src[1];
    intr_handle_t ha = NULL, hb = NULL;
    int first = src_take(a, ESP_INTR_FLAG_LEVEL1, &ha);
    int same = src_take(a, ESP_INTR_FLAG_LEVEL1, &hb);
    int edge = src_take(b, ESP_INTR_FLAG_SHARED | ESP_INTR_FLAG_EDGE, &hb);
    int left = ll_intr_free(ha);
    REPORT(!first && same && edge && !left,
           "refusals: %d, the same source again 0x%x, shared on an edge 0x%x, free %d", first, (unsigned)same,
           (unsigned)edge, left);
}

/* ----- the bus to the analog registers: the divider of the PLL the CPU runs on, read from both cores ----- */

#define BUS_READS 2000

typedef struct {
    uint8_t  expect;
    int      wrong;
    uint32_t us;
} bus_t;

static void bus_read(void *arg)
{
    bus_t *b = arg;
    int64_t t0 = duneos_hal_monotonic_us();
    for (int i = 0; i < BUS_READS; i++)
        b->wrong += PLL_DIVIDER() != b->expect;
    b->us = (uint32_t)(duneos_hal_monotonic_us() - t0);
}

static volatile bool s_bus_stop;

static void bus_meanwhile(void *arg)
{
    bus_t *b = arg;
    while (!s_bus_stop)
        b->wrong += PLL_DIVIDER() != b->expect;
    b->us = 1;
    osal_task_delete(NULL);
}

static void probe_bus(void)
{
    bus_t alone = { .expect = PLL_DIVIDER() }, both = alone;
    static bus_t far;
    far = alone;
    bus_read(&alone);
    s_bus_stop = false;
    const osal_task_config_t cfg = {
        .name = "bus_probe", .func = bus_meanwhile, .arg = &far, .stack_size = STACK, .priority = 5,
        .core_id = 1 - osal_core_id(),
    };
    bool two = osal_task_create(&cfg, NULL) == 0;
    bus_read(&both);
    s_bus_stop = true;
    while (two && !*(volatile uint32_t *)&far.us)
        osal_delay_ms(1);
    int wrong = alone.wrong + both.wrong + far.wrong;
    REPORT(two && !wrong, "analog bus: %d reads of 0x%02x, %u ns each, %u with the other core on it, %d wrong", BUS_READS,
           alone.expect, (unsigned)(alone.us * 1000u / BUS_READS), (unsigned)(both.us * 1000u / BUS_READS),
           wrong);
}

/* ----- the RTC block's interrupt ----- */

#if SOC_LP_PERIPH_SHARE_INTERRUPT

#define RTC_ALARMS     20
#define RTC_TICKS      50u          /* a third of a millisecond of the slow clock */
#define RTC_WAIT_US    2000u

static volatile bool     s_rtc_armed;
static volatile uint32_t s_rtc_seen, s_rtc_again;

static void IRAM_ATTR rtc_disarm(void)
{
    REG_CLR_BIT(RTC_CNTL_SLP_TIMER1_REG, RTC_CNTL_MAIN_TIMER_ALARM_EN);
}

/* The ESP32's enable bit stays set (R/W in its reference manual, WO in the ESP32-S3's), and the time stays past
 * the alarm: the event comes back about two slow clocks after each clear until the alarm is off. The bit may
 * take one of them to act, hence one more call allowed per alarm. */
static void IRAM_ATTR on_rtc_alarm(void *arg)
{
    (void)arg;
    if (!s_rtc_armed) {
        s_rtc_again++;
        return;
    }
    s_rtc_armed = false;
    rtc_disarm();
    s_rtc_seen++;
}

static uint32_t rtc_alarms(void)
{
    s_rtc_seen = s_rtc_again = 0;
    for (int i = 0; i < RTC_ALARMS; i++) {
        uint64_t at = rtc_time_get() + RTC_TICKS;
        REG_WRITE(RTC_CNTL_SLP_TIMER0_REG, (uint32_t)at);
        REG_WRITE(RTC_CNTL_SLP_TIMER1_REG, (uint32_t)(at >> 32));
        REG_WRITE(RTC_CNTL_INT_CLR_REG, RTC_CNTL_MAIN_TIMER_INT_ENA);
        s_rtc_armed = true;
        REG_SET_BIT(RTC_CNTL_SLP_TIMER1_REG, RTC_CNTL_MAIN_TIMER_ALARM_EN);
        duneos_hal_delay_us(RTC_WAIT_US);
        rtc_disarm();
    }
    return s_rtc_seen;
}

static void rtc_enable(bool on)
{
    LL_RTC_ENTER();
    if (on)
        REG_SET_BIT(RTC_CNTL_INT_ENA_REG, RTC_CNTL_MAIN_TIMER_INT_ENA);
    else
        REG_CLR_BIT(RTC_CNTL_INT_ENA_REG, RTC_CNTL_MAIN_TIMER_INT_ENA);
    LL_RTC_EXIT();
}

static void probe_rtc(void)
{
    uint32_t before = REG_READ(RTC_CNTL_INT_ENA_REG);
    int rc = rtc_isr_register(on_rtc_alarm, NULL, RTC_CNTL_MAIN_TIMER_INT_ENA, RTC_INTR_FLAG_IRAM);
    rtc_enable(true);
    uint32_t seen = rtc_alarms(), more = s_rtc_again;
    int left = rtc_isr_deregister(on_rtc_alarm, NULL);
    uint32_t after = rtc_alarms();
    rtc_enable(false);
    int again = rtc_isr_deregister(on_rtc_alarm, NULL);
    bool ok = !rc && seen == RTC_ALARMS && more <= RTC_ALARMS && !left && after == 0 && again &&
              REG_READ(RTC_CNTL_INT_ENA_REG) == before;
    REPORT(ok, "rtc interrupt: %u alarms of %d, %u calls more, %u once its handler left, enabled %08x before and after",
           (unsigned)seen, RTC_ALARMS, (unsigned)more, (unsigned)after, (unsigned)before);
}

#else

static void probe_rtc(void)
{
    REPORT(true, "rtc interrupt: %s", "none on this chip");
}

#endif

/* ----- the chip's temperature, as the PHY reads it ----- */

#if CONFIG_IDF_TARGET_ESP32S3
static void probe_temperature(void)
{
    temperature_sensor_power_acquire();
    int first = temp_sensor_get_raw_value(NULL);
    int second = temp_sensor_get_raw_value(NULL);
    temperature_sensor_power_release();
    REPORT(first > 0 && first < 90 && second - first < 4 && first - second < 4,
           "temperature: %d then %d C", first, second);
}
#endif

static void analog(const char *when)
{
#if CONFIG_IDF_TARGET_ESP32
    klog_i(TAG, "analog %s: sar power %08x", when, (unsigned)REG_READ(SENS_SAR_MEAS_WAIT2_REG));
#elif CONFIG_IDF_TARGET_ESP32S3
    klog_i(TAG, "analog %s: sar power %08x clock %08x bus %08x %08x", when,
           (unsigned)REG_READ(SENS_SAR_POWER_XPD_SAR_REG), (unsigned)REG_READ(SENS_SAR_PERI_CLK_GATE_CONF_REG),
           (unsigned)REG_READ(ANA_CONFIG_REG), (unsigned)REG_READ(ANA_CONFIG2_REG));
#else
    klog_i(TAG, "analog %s: sar power %08x", when, (unsigned)REG_READ(RTCADC_FORCE_WPD_SAR_REG));
#endif
}

/* ----- the gates: the same drivers must have opened the same clocks with either owner ----- */

static void gates(const char *when)
{
#if CONFIG_IDF_TARGET_ESP32
    klog_i(TAG, "gates %s: clk %08x rst %08x radio clk %08x rst %08x", when,
           (unsigned)DPORT_REG_READ(DPORT_PERIP_CLK_EN_REG), (unsigned)DPORT_REG_READ(DPORT_PERIP_RST_EN_REG),
           (unsigned)DPORT_REG_READ(DPORT_WIFI_CLK_EN_REG), (unsigned)DPORT_REG_READ(DPORT_CORE_RST_EN_REG));
#elif CONFIG_IDF_TARGET_ESP32S3
    klog_i(TAG, "gates %s: clk %08x %08x rst %08x %08x radio clk %08x rst %08x", when,
           (unsigned)REG_READ(SYSTEM_PERIP_CLK_EN0_REG), (unsigned)REG_READ(SYSTEM_PERIP_CLK_EN1_REG),
           (unsigned)REG_READ(SYSTEM_PERIP_RST_EN0_REG), (unsigned)REG_READ(SYSTEM_PERIP_RST_EN1_REG),
           (unsigned)REG_READ(SYSTEM_WIFI_CLK_EN_REG), (unsigned)REG_READ(SYSTEM_CORE_RST_EN_REG));
#else
    klog_i(TAG, "gates %s: clk %08x %08x %08x %08x rst %08x %08x %08x", when,
           (unsigned)REG_READ(HP_SYS_CLKRST_SOC_CLK_CTRL0_REG), (unsigned)REG_READ(HP_SYS_CLKRST_SOC_CLK_CTRL1_REG),
           (unsigned)REG_READ(HP_SYS_CLKRST_SOC_CLK_CTRL2_REG), (unsigned)REG_READ(HP_SYS_CLKRST_SOC_CLK_CTRL3_REG),
           (unsigned)REG_READ(HP_SYS_CLKRST_HP_RST_EN0_REG), (unsigned)REG_READ(HP_SYS_CLKRST_HP_RST_EN1_REG),
           (unsigned)REG_READ(HP_SYS_CLKRST_HP_RST_EN2_REG));
#endif
}

static void gates_later(void *arg)
{
    (void)arg;
    osal_delay_ms(LATER_MS);
    gates("later");
    analog("later");
    osal_task_delete(NULL);
}

static void chip_probe_run(void)
{
    src_open(&s_src[0], 0);
    src_open(&s_src[1], 1);
    static void (*const steps[])(void) = {
        probe_latency, probe_shared, probe_leave, probe_flash, probe_refusals, probe_bus, probe_rtc,
#if CONFIG_IDF_TARGET_ESP32S3
        probe_temperature,
#endif
    };
    enum { STEPS = sizeof(steps) / sizeof(steps[0]) };
    for (int i = 0; i < PASSES; i++) {
        s_last_pass = i == PASSES - 1;
        if (s_last_pass)
            klog_i(TAG, "backend=%s, esp-idf 6.1.1, core %d", &duneos_hal_chip_idf_marker ? "idf" : "ll",
                   osal_core_id());
        char kept[STEPS * 8 + 1];
        size_t at = 0;
        int all = 0;
        for (int n = 0; n < STEPS; n++) {
            uint32_t before = internal_free();
            steps[n]();
            osal_delay_ms(SETTLE_MS);
            int held = (int)(before - internal_free());
            all += held;
            at += (size_t)snprintf(kept + at, sizeof(kept) - at, " %d", held);
        }
        klog_i(TAG, "pass %d: %d wrong so far, %d B of internal RAM not returned%s, by step:%s", i + 1, s_failed, all,
               !s_last_pass ? "" : all == 0 && s_failed == 0 ? " ok" : " FAIL", kept);
    }
    src_close(&s_src[0]);
    src_close(&s_src[1]);
    gates("at the start");
    analog("at the start");
    const osal_task_config_t cfg = {
        .name = "chip_probe", .func = gates_later, .stack_size = STACK, .priority = 1, .core_id = OSAL_CORE_ANY,
    };
    (void)osal_task_create(&cfg, NULL);
}

DUNEOS_DRIVER_REGISTER(9, chip_probe_run);
