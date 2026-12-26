/*
 * The ESP32-S3's alarm code (arch/xtensa_esp32s3/sched/dsched_esp32s3.c) on made-up registers. The chip is thought to
 * lose an alarm whose target is replaced while the comparator runs; both ways it could are here: the comparator drops
 * the new target, or it takes it and stays silent because the old one had passed too.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#define BASE 0x60023000u
#define CORES 2u

enum { DROPS, SILENT };

static uint32_t reg[64], other;     /* `other`: the registers of the rest of the chip */
static struct { uint64_t target; uint32_t conf; int on, met; } cmp[CORES];
static uint32_t conf_before;
static uint64_t ticks = 16000;
static unsigned core_now, model, raw;
static int conf_unlocked, started;

static volatile uint32_t *at(uint32_t addr);
#define R(addr) (*at((uint32_t)(addr)))
#define BARRIER() ((void)0)
#define DSCHED_XTENSA_CHAIN
#include "../../../arch/xtensa_esp32s3/sched/dsched_esp32s3.c"

#define REG(a) reg[((a) - BASE) / 4u]

static void compare(void)
{
    for (unsigned c = 0; c < CORES; c++) {
        int met = cmp[c].on && ((ticks - cmp[c].target) & ((1ull << 52) - 1u)) < (1ull << 51);
        if (met && !cmp[c].met) {
            raw |= 1u << c;
        }
        cmp[c].met = met;
    }
}

/* The effect of the write before, then a little time. */
static void settle(void)
{
    if (REG(SYSTIMER_CONF_REG) != conf_before) {
        conf_before = REG(SYSTIMER_CONF_REG);
        for (unsigned c = 0; c < CORES; c++) {
            cmp[c].on = (conf_before & SYSTIMER_CONF_TARGET(c)) != 0u;
        }
        compare();
    }
    for (unsigned c = 0; c < CORES; c++) {
        if (REG(COMP_LOAD(c)) != 0u) {
            REG(COMP_LOAD(c)) = 0u;
            if (model != DROPS || !cmp[c].on) {
                cmp[c].target = ((uint64_t)REG(TARGET_HI(c)) << 32) | REG(TARGET_LO(c));
            }
        }
    }
    raw &= ~REG(SYSTIMER_INT_CLR_REG);
    REG(SYSTIMER_INT_CLR_REG) = 0u;
    if (REG(SYSTIMER_UNIT0_OP_REG) & SYSTIMER_TIMER_UNIT0_UPDATE) {
        REG(SYSTIMER_UNIT0_OP_REG) = SYSTIMER_TIMER_UNIT0_VALUE_VALID;
        REG(SYSTIMER_UNIT0_VALUE_LO_REG) = (uint32_t)ticks;
        REG(SYSTIMER_UNIT0_VALUE_HI_REG) = (uint32_t)(ticks >> 32);
    }
    ticks += 1u;
    compare();
    REG(SYSTIMER_INT_ST_REG) = raw & REG(SYSTIMER_INT_ENA_REG);
}

static volatile uint32_t *at(uint32_t addr)
{
    settle();
    conf_unlocked += started && addr == SYSTIMER_CONF_REG && g_conf_lock == 0u;
    return addr - BASE < sizeof reg ? &reg[(addr - BASE) / 4u] : &other;
}

static unsigned fired[CORES], pulses[CORES];

unsigned dsched_port_core_id(void) { return core_now; }
dsched_irq_t dsched_port_irq_off(void) { return (dsched_irq_t){ 0 }; }
void dsched_port_irq_restore(dsched_irq_t s) { (void)s; }
void dsched_esp32s3_pulse(void) { pulses[core_now]++; }

/* Passed already, about to pass, later, much later or never. */
static uint64_t some_deadline(void)
{
    uint64_t now = ticks >> 4;
    switch (rand() % 6) {
    case 0:  return now - (uint64_t)(rand() % 50);
    case 1:  return now;
    case 2:  return now + (uint64_t)(rand() % 3);
    case 3:  return now + (uint64_t)(rand() % 2000);
    case 4:  return now + (uint64_t)(rand() % 300000);
    default: return UINT64_MAX;
    }
}

void dsched_on_timer(void)
{
    fired[core_now]++;
    if (rand() % 4 != 0) {
        dsched_port_timer_arm(some_deadline());
    }
}

static void run(unsigned how)
{
    memset(reg, 0, sizeof reg);
    memset(cmp, 0, sizeof cmp);
    memset(g_pulse, 0, sizeof g_pulse);
    memset(g_late, 0, sizeof g_late);
    raw = 0;
    conf_before = 0;
    started = 0;
    model = how;
    memset(fired, 0, sizeof fired);
    memset(pulses, 0, sizeof pulses);
    for (core_now = 0; core_now < CORES; core_now++) {
        dsched_esp32s3_alarm_start();
    }
    started = 1;
    const uint64_t begin = ticks >> 4;
    unsigned lost = 0;
    for (unsigned n = 0; n < 200000u && lost == 0u; n++) {
        core_now = (unsigned)rand() % CORES;
        if (rand() % 3 == 0) {
            dsched_port_timer_arm(some_deadline());
        }
        ticks += (uint64_t)(rand() % (rand() % 50 == 0 ? 400000 : 200));
        for (core_now = 0; core_now < CORES; core_now++) {
            for (int again = 0; again < 100; again++) {
                (void)at(SYSTIMER_INT_ST_REG);
                if ((REG(SYSTIMER_INT_ST_REG) & (1u << core_now)) == 0u) {
                    break;
                }
                dsched_esp32s3_timer_irq();
            }
            /* Nothing is pending: whatever this core waits for is still ahead of it. */
            uint64_t next = g_deadline[core_now] < g_pulse[core_now] ? g_deadline[core_now] : g_pulse[core_now];
            lost += (ticks >> 4) > next + 2u && (raw & (1u << core_now)) == 0u;
        }
    }
    CHECK(lost == 0u);
    const uint64_t took = (ticks >> 4) - begin;
    for (unsigned c = 0; c < CORES; c++) {
        CHECK(fired[c] > 1000u);
        CHECK(pulses[c] > took / 130000u);
    }
    CHECK(conf_unlocked == 0);
}

int main(void)
{
    srand(1);
    run(DROPS);
    run(SILENT);
    return t_report("test_s3_alarm");
}
