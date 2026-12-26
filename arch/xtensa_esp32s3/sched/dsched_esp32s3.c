/*
 * dsched_esp32s3.c — the ESP32-S3 half of the scheduler port (dsched_port.h, ADR 089).
 *
 *   clock      SYSTIMER unit 0: 52 bits at 16 MHz from the crystal, whatever the cores' speed
 *   timer      SYSTIMER target n for core n; the bit that enables it shares a register with the other's
 *   directed   SYSTEM_CPU_INTR_FROM_CPU_n: a level that core n clears before it calls the scheduler
 *   interrupt
 */
#include <stdint.h>

#include "esp32s3_regs.h"

#include "dsched_esp32s3.h"
#include "dsched_xtensa.h"
#include "duneos/dsched.h"

#define IRAM __attribute__((section(".iram1.dsched")))
#ifndef R    /* a test on the PC brings its own registers */
#define R(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define BARRIER() __asm__ volatile("memw" : : : "memory")
#endif

/* Two level-1 lines of the interrupt matrix, the same on both cores. */
#define LINE_TIMER 12u
#define LINE_IPI   13u
#define LINE_NONE  16u     /* an internal timer's line: the reset value of the matrix, connected to nothing */

#define MAP_CORE_STRIDE (INTERRUPT_CORE1_MAC_INTR_MAP_REG - INTERRUPT_CORE0_MAC_INTR_MAP_REG)
#define MAP_FIRST       INTERRUPT_CORE0_MAC_INTR_MAP_REG
#define MAP_LAST        INTERRUPT_CORE0_DMA_EXTMEM_REJECT_INT_MAP_REG

#define TARGET_HI(c) (SYSTIMER_TARGET0_HI_REG + 8u * (c))
#define TARGET_LO(c) (SYSTIMER_TARGET0_LO_REG + 8u * (c))
#define REAL_LO(c)   (SYSTIMER_REAL_TARGET0_LO_REG + 8u * (c))
#define REAL_HI(c)   (SYSTIMER_REAL_TARGET0_HI_REG + 8u * (c))
#define COMP_LOAD(c) (SYSTIMER_COMP0_LOAD_REG + 4u * (c))
#define FROM_CPU(c)  (SYSTEM_CPU_INTR_FROM_CPU_0_REG + 4u * (c))

/* A target counts as passed when it is up to 2^51 ticks behind the counter, so "never" is the furthest one ahead. */
#define TICKS_NEVER ((1ull << 51) - 1u)

/* Two microseconds: more than a target takes to reach the comparator. */
#define NEAR_TICKS 32u

static uint64_t g_deadline[DSCHED_NUM_CORES];
static uint32_t g_missed[DSCHED_NUM_CORES];     /* alarms the chip did not raise by itself */

#ifdef DSCHED_XTENSA_CHAIN
/* ESP-IDF's interrupt watchdog wants a sign of life of each core, which was FreeRTOS's tick: the alarm comes at least
 * this often, and calls dsched_esp32s3_pulse(). */
#define PULSE_US 100000u
static uint64_t g_pulse[DSCHED_NUM_CORES];
static uint32_t g_late[DSCHED_NUM_CORES];
#define EARLIEST(core, deadline) ((deadline) < g_pulse[core] ? (deadline) : g_pulse[core])
#else
#define EARLIEST(core, deadline) (deadline)
#endif

/* The value is latched for both cores in the same registers: the low half is read again to see that the other core did
 * not latch another one in between. */
IRAM static uint64_t ticks_now(void)
{
    R(SYSTIMER_UNIT0_OP_REG) = SYSTIMER_TIMER_UNIT0_UPDATE;
    while ((R(SYSTIMER_UNIT0_OP_REG) & SYSTIMER_TIMER_UNIT0_VALUE_VALID) == 0u) {
    }
    uint32_t lo = R(SYSTIMER_UNIT0_VALUE_LO_REG);
    for (;;) {
        uint32_t hi = R(SYSTIMER_UNIT0_VALUE_HI_REG);
        uint32_t again = R(SYSTIMER_UNIT0_VALUE_LO_REG);
        if (again == lo) {
            return ((uint64_t)hi << 32) | lo;
        }
        lo = again;
    }
}

IRAM uint64_t dsched_port_now_us(void)
{
    return ticks_now() >> 4;
}

static uint32_t g_conf_lock;

IRAM static void conf_lock(void)
{
    while (__atomic_exchange_n(&g_conf_lock, 1u, __ATOMIC_ACQUIRE) != 0u) {
    }
}

IRAM static void conf_unlock(void)
{
    __atomic_store_n(&g_conf_lock, 0u, __ATOMIC_RELEASE);
}

/* The comparator is off while its target changes, as in every use ESP-IDF makes of it: with it on, a CardPuter at rest
 * had a target pass without an interrupt every few minutes. */
IRAM static void target_load(unsigned core, uint64_t ticks)
{
    conf_lock();
    R(SYSTIMER_CONF_REG) &= ~SYSTIMER_CONF_TARGET(core);
    R(TARGET_HI(core)) = (uint32_t)(ticks >> 32);
    R(TARGET_LO(core)) = (uint32_t)ticks;
    R(COMP_LOAD(core)) = 1u;
    R(SYSTIMER_CONF_REG) |= SYSTIMER_CONF_TARGET(core);
    conf_unlock();
}

/* Called with interrupts masked. Nothing else would wake an idle core, so an alarm for now, or nearly, is seen to be
 * raised, and is asked for again if it was not, each time twice as far ahead: an emulator takes long over a register. */
IRAM static void alarm_set(unsigned core, uint64_t deadline_us)
{
    uint64_t ticks = deadline_us > (TICKS_NEVER >> 4) ? TICKS_NEVER : deadline_us << 4;
    for (uint32_t ahead = 2u * NEAR_TICKS;; ahead *= 2u) {
        target_load(core, ticks);
        uint64_t loaded = ticks_now();
        if (ticks > loaded + NEAR_TICKS) {
            return;
        }
        uint64_t end = (ticks > loaded ? ticks : loaded) + NEAR_TICKS;
        do {
            if (R(SYSTIMER_INT_ST_REG) & (1u << core)) {
                return;
            }
        } while (ticks_now() <= end);
        g_missed[core]++;
        ticks = ticks_now() + ahead;
    }
}

#ifdef DSCHED_XTENSA_CHAIN
void dsched_esp32s3_alarm_start(void)
{
    unsigned c = dsched_port_core_id();
    R(SYSTIMER_TARGET0_CONF_REG + 4u * c) = 0u;        /* one shot, counter unit 0 */
    dsched_irq_t s = dsched_port_irq_off();
    conf_lock();
    R(SYSTIMER_INT_ENA_REG) |= 1u << c;
    conf_unlock();
    dsched_port_timer_arm(UINT64_MAX);
    dsched_port_irq_restore(s);
}
#endif

IRAM void dsched_port_timer_arm(uint64_t deadline_us)
{
    dsched_irq_t s = dsched_port_irq_off();
    unsigned c = dsched_port_core_id();
    g_deadline[c] = deadline_us;
    alarm_set(c, EARLIEST(c, deadline_us));
    BARRIER();
    dsched_port_irq_restore(s);
}

/* Cleared first, then compared: an alarm armed again meanwhile stays pending, and one that was moved away does not
 * reach the core. */
#ifdef DSCHED_XTENSA_CHAIN
IRAM void dsched_esp32s3_timer_irq(void)
#else
IRAM static void timer_irq(void)
#endif
{
    unsigned c = dsched_port_core_id();
    R(SYSTIMER_INT_CLR_REG) = 1u << c;
    (void)R(SYSTIMER_INT_ST_REG);
    uint64_t deadline = g_deadline[c];
#ifdef DSCHED_XTENSA_CHAIN
    uint64_t now = dsched_port_now_us();
    if (now >= g_pulse[c]) {
        if (g_pulse[c] != 0u && now - g_pulse[c] > g_late[c]) {
            g_late[c] = (uint32_t)(now - g_pulse[c]);
        }
        g_pulse[c] = now + PULSE_US;
        dsched_esp32s3_pulse();
    }
    if (deadline == UINT64_MAX || now < deadline) {
        alarm_set(c, EARLIEST(c, deadline));
        return;
    }
#else
    if (deadline == UINT64_MAX) {
        return;
    }
    if (dsched_port_now_us() < deadline) {
        alarm_set(c, deadline);
        return;
    }
#endif
    g_deadline[c] = UINT64_MAX;
    alarm_set(c, EARLIEST(c, UINT64_MAX));
    dsched_on_timer();
}

#ifdef DSCHED_XTENSA_CHAIN
static int32_t from_now(uint64_t t_us, uint64_t now)
{
    int64_t d = (int64_t)(t_us - now);
    return d > INT32_MAX ? INT32_MAX : d < INT32_MIN ? INT32_MIN : (int32_t)d;
}

void dsched_esp32s3_alarm(unsigned c, dsched_esp32s3_alarm_t *out)
{
    const uint64_t now = dsched_port_now_us();
    const uint64_t written = ((uint64_t)R(TARGET_HI(c)) << 32) | R(TARGET_LO(c));
    const uint64_t loaded = ((uint64_t)R(REAL_HI(c)) << 32) | R(REAL_LO(c));
    *out = (dsched_esp32s3_alarm_t){
        .pulse_in = from_now(g_pulse[c], now),
        .deadline_in = g_deadline[c] == UINT64_MAX ? INT32_MAX : from_now(g_deadline[c], now),
        .written_in = from_now(written >> 4, now),
        .loaded_in = from_now(loaded >> 4, now),
        .raised = (R(SYSTIMER_INT_ST_REG) >> c) & 1u,
        .late_us = g_late[c],
        .missed = g_missed[c],
    };
}

void dsched_esp32s3_alarm_regs(uint32_t out[5])
{
    out[0] = R(SYSTIMER_CONF_REG);
    out[1] = R(SYSTIMER_INT_ENA_REG);
    out[2] = R(SYSTIMER_INT_RAW_REG);
    out[3] = R(SYSTIMER_TARGET0_CONF_REG);
    out[4] = R(SYSTIMER_TARGET0_CONF_REG + 4u);
}
#endif

#ifndef DSCHED_XTENSA_CHAIN
IRAM void dsched_port_ipi(unsigned core)
{
    BARRIER();
    R(FROM_CPU(core)) = 1u;
    BARRIER();
}

IRAM static void ipi_irq(void)
{
    unsigned c = dsched_port_core_id();
    R(FROM_CPU(c)) = 0u;
    (void)R(FROM_CPU(c));
    BARRIER();
    dsched_on_ipi();
}

void dsched_esp32s3_clock_init(void)
{
    R(SYSTIMER_INT_ENA_REG) = 0u;
    for (unsigned c = 0; c < DSCHED_NUM_CORES; c++) {
        g_deadline[c] = UINT64_MAX;
        R(SYSTIMER_TARGET0_CONF_REG + 4u * c) = 0u;    /* one shot, counter unit 0 */
        alarm_set(c, UINT64_MAX);
        R(FROM_CPU(c)) = 0u;
    }
    R(SYSTIMER_CONF_REG) = SYSTIMER_CONF_RUN;
    R(SYSTIMER_INT_CLR_REG) = 7u;
    R(SYSTIMER_INT_ENA_REG) = 3u;
    dsched_xtensa_irq_handler(LINE_TIMER, timer_irq);
    dsched_xtensa_irq_handler(LINE_IPI, ipi_irq);
}

void dsched_esp32s3_core_irqs(void)
{
    unsigned c = dsched_port_core_id();
    uint32_t bank = c * MAP_CORE_STRIDE;
    for (uint32_t a = MAP_FIRST; a <= MAP_LAST; a += 4u) {
        R(a + bank) = LINE_NONE;
    }
    R(INTERRUPT_CORE0_SYSTIMER_TARGET0_INT_MAP_REG + 4u * c + bank) = LINE_TIMER;
    R(INTERRUPT_CORE0_CPU_INTR_FROM_CPU_0_MAP_REG + 4u * c + bank) = LINE_IPI;
    BARRIER();
    dsched_xtensa_irq_enable(LINE_TIMER);
    dsched_xtensa_irq_enable(LINE_IPI);
}

/* The ROM waits on core 1 for an address in CORE_1_CONTROL_1, then jumps there. */
void dsched_esp32s3_start_core1(void (*entry)(void))
{
    R(SYSTEM_CORE_1_CONTROL_1_REG) = 0u;
    R(RTC_CNTL_OPTIONS0_REG) &= ~RTC_CNTL_SW_STALL_APPCPU_C0_M;
    R(RTC_CNTL_SW_CPU_STALL_REG) &= ~RTC_CNTL_SW_STALL_APPCPU_C1_M;
    R(SYSTEM_CORE_1_CONTROL_0_REG) = SYSTEM_CONTROL_CORE_1_CLKGATE_EN | SYSTEM_CONTROL_CORE_1_RESETING;
    BARRIER();
    R(SYSTEM_CORE_1_CONTROL_0_REG) = SYSTEM_CONTROL_CORE_1_CLKGATE_EN;
    R(SYSTEM_CORE_1_CONTROL_1_REG) = (uint32_t)(uintptr_t)entry;
}
#endif
