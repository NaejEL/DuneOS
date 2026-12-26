#include "rv_cpu.h"

/* Wired to nothing (datasheet 3.8.6.1.2). */
#define SPARE_IRQ 47u

__attribute__((noinline)) static uint32_t irq_recurse(uint32_t n)
{
    volatile uint8_t pad[32];
    pad[0] = (uint8_t)n;
    uint32_t r = n < 0xFFFFFFF0u ? irq_recurse(n + 1u) : 0u;
    return r + pad[0];
}

static void irq_overflow_handler(void)
{
    (void)irq_recurse(0u);
}

/* PMPCFGM0 bit 1: the port's guard under the interrupt stack. */
int bare_arch_irqstack_limited(void)
{
    uint32_t guards;
    __asm__ volatile("csrr %0, 0xbd0" : "=r"(guards));
    return (guards & 2u) != 0u;
}

/* The kinds of bare_internal.h. */
void bare_arch_inject_fault(int kind)
{
    switch (kind) {
    case 0:
        {
            volatile uint32_t sink = *(volatile uint32_t *)0x00800000u;
            (void)sink;
        }
        break;
    case 1:
        __asm__ volatile("unimp");
        break;
    case 3:
        rv_irq_table[SPARE_IRQ] = irq_overflow_handler;
        __asm__ volatile("csrs 0xbe0, %0\n\tcsrs 0xbe2, %0"
                         : : "r"((1u << (16u + SPARE_IRQ % 16u)) | (SPARE_IRQ / 16u)) : "memory");
        break;
    default:
        rv_irqs_off();
        for (;;)
            rv_nop();
    }
}
