/*
 * The ESP32-S3's alarm code (arch/xtensa_esp32s3/sched/dsched_esp32s3.c) on made-up registers. A CardPuter was seen
 * with a target it had taken, long past, and no interrupt. Three ways a comparator can come to that: replaced while it
 * runs, a target is taken but not waited for; one that comes right after another that had passed too is no news; one
 * that passes while it is being loaded goes unseen.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tassert.h"

#define BASE 0x60023000u
#define CORES 2u

enum { UNARMED, SILENT, UNSEEN };

static uint32_t reg[64], other;     /* `other`: the registers of the rest of the chip */
static struct { uint64_t target; uint32_t conf; int on, met, armed; } cmp[CORES];
static uint32_t conf_before;
static uint64_t ticks = 16000;
static unsigned core_now, model, raw;
static int conf_unlocked, started;
static unsigned access_ticks = 1u;      /* what one register access costs */

static volatile uint32_t *at(uint32_t addr);
#define R(addr) (*at((uint32_t)(addr)))
#define BARRIER() ((void)0)
#define DSCHED_XTENSA_CHAIN
#include "../../../arch/xtensa_esp32s3/sched/dsched_esp32s3.c"

#define REG(a) reg[((a) - BASE) / 4u]

static void compare(void)
{
    for (unsigned c = 0; c < CORES; c++) {
        int met = cmp[c].on && cmp[c].armed && ((ticks - cmp[c].target) & ((1ull << 52) - 1u)) < (1ull << 51);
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
            int on = (conf_before & SYSTIMER_CONF_TARGET(c)) != 0u;
            if (on && !cmp[c].on) {
                cmp[c].armed = model != UNSEEN || cmp[c].target > ticks;
            }
            cmp[c].on = on;
        }
        compare();
    }
    for (unsigned c = 0; c < CORES; c++) {
        if (REG(COMP_LOAD(c)) != 0u) {
            REG(COMP_LOAD(c)) = 0u;
            cmp[c].target = ((uint64_t)REG(TARGET_HI(c)) << 32) | REG(TARGET_LO(c));
            if (model == UNARMED && cmp[c].on) {
                cmp[c].armed = 0;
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
    ticks += access_ticks;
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
    memset(g_missed, 0, sizeof g_missed);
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
            /* Nothing is pending. What this core waits for is ahead of it, or comes within microseconds. */
            uint64_t next = g_deadline[core_now] < g_pulse[core_now] ? g_deadline[core_now] : g_pulse[core_now];
            if ((ticks >> 4) > next) {
                ticks += (10u << 4) * access_ticks;
                (void)at(SYSTIMER_INT_ST_REG);
                lost += (raw & (1u << core_now)) == 0u;
            }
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
    run(UNARMED);
    CHECK(g_missed[0] + g_missed[1] == 0u);
    run(SILENT);
    CHECK(g_missed[0] + g_missed[1] == 0u);
    run(UNSEEN);
    CHECK(g_missed[0] + g_missed[1] > 100u);
    access_ticks = 100u;     /* an emulator: the target asked for again has passed too */
    run(UNSEEN);
    return t_report("test_s3_alarm");
}
