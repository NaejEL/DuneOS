/*
 * contract_core.c — the stand-in for the scheduler core under the port-contract suite. It implements the
 * entry points a port calls (dsched_init, dsched_start, dsched_switch, dsched_on_ipi, dsched_on_timer,
 * dsched_task_exit) with two tasks per core, "main" and "partner", that alternate at every switch.
 */
#include "contract.h"

#include "duneos/dsched.h"

#define MAIN_STACK    8192u
#define PARTNER_STACK 2048u
#define IDLE_UNUSED   0u

typedef struct {
    void    *sp[2];
    int      cur;
    uint32_t started;
} fake_core_t;

static fake_core_t g_fake[DSCHED_NUM_CORES];
static uint8_t g_main_stack[DSCHED_NUM_CORES][MAIN_STACK] __attribute__((aligned(DSCHED_STACK_ALIGN)));
static uint8_t g_part_stack[DSCHED_NUM_CORES][PARTNER_STACK] __attribute__((aligned(DSCHED_STACK_ALIGN)));

volatile uint32_t contract_switches_from_main[DSCHED_NUM_CORES];
volatile uint32_t contract_switches_total[DSCHED_NUM_CORES];
volatile uint32_t contract_ipi_calls[DSCHED_NUM_CORES];
volatile uint32_t contract_ipi_seen[DSCHED_NUM_CORES];
_Atomic uint32_t  contract_ipi_req[DSCHED_NUM_CORES];
volatile uint32_t contract_timer_calls[DSCHED_NUM_CORES];
volatile uint64_t contract_timer_at[DSCHED_NUM_CORES];
volatile uint32_t contract_in_irq_in_timer[DSCHED_NUM_CORES];
volatile int      contract_timer_tick_mode[DSCHED_NUM_CORES];
volatile int      contract_regs_mode[DSCHED_NUM_CORES];

#define TICK_US 150u

void dsched_init(const dsched_hooks_t *hooks)
{
    (void)hooks;
}

static void main_entry(void *arg)
{
    contract_run((unsigned)(uintptr_t)arg);
}

static void partner_entry(void *arg)
{
    contract_partner_loop((unsigned)(uintptr_t)arg);
}

void dsched_start(void *idle_stack, uint32_t idle_stack_size)
{
    (void)idle_stack;
    (void)idle_stack_size;
    unsigned c = dsched_port_core_id();
    fake_core_t *k = &g_fake[c];
    k->sp[0] = dsched_port_ctx_init(g_main_stack[c], MAIN_STACK, main_entry, (void *)(uintptr_t)c);
    k->sp[1] = dsched_port_ctx_init(g_part_stack[c], PARTNER_STACK, partner_entry, (void *)(uintptr_t)c);
    k->cur = -1;
    dsched_port_switch_request();
    dsched_port_panic("start returned");
}

void *dsched_switch(void *saved)
{
    unsigned c = dsched_port_core_id();
    fake_core_t *k = &g_fake[c];
    contract_switches_total[c]++;
    if (k->cur >= 0) {
        k->sp[k->cur] = saved;
        if (k->cur == 0) {
            contract_switches_from_main[c]++;
        }
        k->cur = 1 - k->cur;
    } else {
        k->cur = 0;
    }
    return k->sp[k->cur];
}

void dsched_on_ipi(void)
{
    unsigned c = dsched_port_core_id();
    contract_ipi_calls[c]++;
    contract_ipi_seen[c] = atomic_load_explicit(&contract_ipi_req[c], memory_order_acquire);
    /* A handler that lasts: a ring that arrives while it runs must still be answered by another call. */
    for (volatile unsigned i = 0; i < (contract_ipi_calls[c] & 7u) * 400u; i++) {
    }
}

void dsched_on_timer(void)
{
    unsigned c = dsched_port_core_id();
    contract_timer_at[c] = dsched_port_now_us();
    contract_in_irq_in_timer[c] = dsched_port_in_irq() ? 1u : 0u;
    contract_timer_calls[c]++;
    if (contract_timer_tick_mode[c]) {
        dsched_port_switch_request();
        dsched_port_timer_arm(dsched_port_now_us() + TICK_US);
    }
}

void dsched_task_exit(void)
{
    dsched_port_panic("a contract task returned");
}

/* The stand-in has no victim to retire: a port that reports a stack fault during the suite has failed it. */
void dsched_stack_fault(void)
{
    dsched_port_panic("the port reported a stack fault during the suite");
}
