#pragma once
/* The Hazard3 cores of the RP2350 under the bare image: trap vectors, interrupt table, fault record. */
#include <stdint.h>

static inline void rv_irqs_off(void) { __asm__ volatile("csrci mstatus, 8" ::: "memory"); }
static inline void rv_irqs_on(void) { __asm__ volatile("csrsi mstatus, 8" ::: "memory"); }
static inline void rv_nop(void) { __asm__ volatile("nop"); }

#define RV_IRQ_COUNT 52u

typedef void (*rv_isr_t)(void);

/* One table for both cores, read by the scheduler port's dispatch. */
extern rv_isr_t rv_irq_table[RV_IRQ_COUNT];
void rv_unexpected_irq(void);

/* The trap vectors until a scheduler port installs its own: every trap is fatal. */
extern void rv_vectors(void);

extern uint32_t __stack_top_core0;
extern uint32_t __stack_top_core1;

/* x[n] is register xn of the faulting code. */
typedef struct {
    uint32_t x[32];
    uint32_t mcause;
    uint32_t mepc;
    uint32_t mstatus;
    uint32_t hart;
} rv_fault_t;

/* Provided by the image: records the fault and goes on to the reporter. Never returns. */
void rv_on_fault(const rv_fault_t *fault) __attribute__((noreturn));
