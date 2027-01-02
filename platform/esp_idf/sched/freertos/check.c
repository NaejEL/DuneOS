/*
 * check.c — the conformance build only: whether a request from one core to the other is ever lost. Each core also wakes
 * by itself ten times a second, which would hide it: during the check it does so every three seconds.
 */
#include "sdkconfig.h"

#if CONFIG_DUNEOS_DIAG_OSAL_CONFORMANCE

#include "rtos_internal.h"

#include <stdio.h>

#include "dsched_esp32s3.h"
#include "duneos/dsched.h"
#include "duneos/dsched_port.h"
#include "duneos/klog.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "esp_rom_sys.h"
#include "hal/wdt_hal.h"

#define PULSE_CHECK_US 3000000u      /* under the task watchdog's five seconds */

/* `answered` is the count of requests the handler found after it cleared the line: two requests may share one interrupt,
 * and at rest the two counts are equal unless one was lost. */
static DRAM_ATTR struct {
    uint32_t sent, answered, handled, worst_us, asked_at;
} s_ipi[portNUM_PROCESSORS];

/* Only while the check is on: the times of the same image are not to pay for it. */
static DRAM_ATTR volatile bool s_on;

void IRAM_ATTR rtos_check_ipi_sent(unsigned core)
{
    if (!s_on) {
        return;
    }
    uint32_t none = 0u;
    __atomic_add_fetch(&s_ipi[core].sent, 1u, __ATOMIC_SEQ_CST);
    __atomic_compare_exchange_n(&s_ipi[core].asked_at, &none, (uint32_t)dsched_port_now_us() | 1u, false,
                                __ATOMIC_SEQ_CST, __ATOMIC_RELAXED);
}

void IRAM_ATTR rtos_check_ipi_cleared(unsigned core)
{
    if (!s_on) {
        return;
    }
    s_ipi[core].handled++;
    s_ipi[core].answered = __atomic_load_n(&s_ipi[core].sent, __ATOMIC_SEQ_CST);
    const uint32_t at = __atomic_exchange_n(&s_ipi[core].asked_at, 0u, __ATOMIC_SEQ_CST);
    const uint32_t took = ((uint32_t)dsched_port_now_us() | 1u) - at;
    if (at != 0u && took > s_ipi[core].worst_us) {
        s_ipi[core].worst_us = took;
    }
}

static void interrupt_watchdog(bool on)
{
    wdt_hal_context_t wdt = { .inst = WDT_MWDT1, .mwdt_dev = &TIMERG1 };
    wdt_hal_write_protect_disable(&wdt);
    if (on) {
        wdt_hal_feed(&wdt);
        wdt_hal_enable(&wdt);
    } else {
        wdt_hal_disable(&wdt);
    }
    wdt_hal_write_protect_enable(&wdt);
}

/* What each wake and each switch pays to the chip's timer: a read of the clock, and the alarm. */
#define TIMER_ROUNDS 500u

static void timer_costs(void)
{
    const uint32_t mhz = esp_rom_get_cpu_ticks_per_us();
    volatile uint32_t sink;
    const dsched_irq_t s = dsched_port_irq_off();
    uint32_t t0 = esp_cpu_get_cycle_count();
    for (unsigned i = 0; i < TIMER_ROUNDS; i++) {
        sink = (uint32_t)dsched_port_now_us();
    }
    const uint32_t read = esp_cpu_get_cycle_count() - t0;
    const uint64_t far = dsched_port_now_us() + 50000u;
    t0 = esp_cpu_get_cycle_count();
    for (unsigned i = 0; i < TIMER_ROUNDS; i++) {
        dsched_port_timer_arm(far);
    }
    const uint32_t arm = esp_cpu_get_cycle_count() - t0;
    dsched_port_ipi((unsigned)xPortGetCoreID());       /* the scheduler sets its own alarm again */
    dsched_port_irq_restore(s);
    (void)sink;
    klog_i("sched", "OSAL-TIMING clock read: %u ns, %u cycles", (unsigned)(read * 1000u / mhz / TIMER_ROUNDS),
           (unsigned)(read / TIMER_ROUNDS));
    klog_i("sched", "OSAL-TIMING alarm set: %u ns, %u cycles", (unsigned)(arm * 1000u / mhz / TIMER_ROUNDS),
           (unsigned)(arm / TIMER_ROUNDS));
}

void rtos_check_begin(void)
{
    interrupt_watchdog(false);
    dsched_esp32s3_pulse_every(PULSE_CHECK_US);
    osal_delay_ms(150);                /* the last short one is over */
    for (unsigned c = 0; c < portNUM_PROCESSORS; c++) {
        s_ipi[c].handled = 0u;
        s_ipi[c].worst_us = 0u;
        (void)dsched_esp32s3_alarm_late(c);
    }
    s_on = true;
}

bool rtos_check_end(void)
{
    bool good = true;
    osal_delay_ms(5);
    s_on = false;
    for (unsigned c = 0; c < portNUM_PROCESSORS; c++) {
        const uint32_t sent = s_ipi[c].sent, open = sent - s_ipi[c].answered;
        const bool ok = open == 0u && sent != 0u;
        char line[128];
        snprintf(line, sizeof line, "OSAL-CONFORMANCE-REQUESTS to_core=%u sent=%u unanswered=%u worst_us=%u interrupts=%u %s", c,
                 (unsigned)sent, (unsigned)open, (unsigned)s_ipi[c].worst_us, (unsigned)s_ipi[c].handled,
                 ok ? "PASS" : "FAIL");
        klog_i("sched", "%s", line);
        printf("%s\n", line);
        snprintf(line, sizeof line, "OSAL-CONFORMANCE-ALARMS core=%u worst_late_us=%u", c, (unsigned)dsched_esp32s3_alarm_late(c));
        klog_i("sched", "%s", line);
        printf("%s\n", line);
        good = good && ok;
    }
    timer_costs();
    dsched_esp32s3_pulse_every(0u);
    osal_delay_ms(PULSE_CHECK_US / 1000u + 200u);       /* the last long one is over */
    interrupt_watchdog(true);
    return good;
}

#endif
