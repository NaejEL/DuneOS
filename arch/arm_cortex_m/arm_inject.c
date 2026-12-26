#include "arm_cpu.h"

/* Interrupt 0 of this core, never used by an image, at the one lowest priority, recursing until MSPLIM stops it: the
 * fault entry then has no room either and the chip resets (ADR 088). */
__attribute__((noinline)) static uint32_t irq_recurse(uint32_t n)
{
    volatile uint8_t pad[64];
    pad[0] = (uint8_t)n;
    uint32_t r = n < 0xFFFFFFF0u ? irq_recurse(n + 1u) : 0u;
    return r + pad[0];
}

static void irq_overflow_handler(void)
{
    (void)irq_recurse(0u);
}

/* An image whose cores set no MSPLIM (the bare image) has no limit for the recursion to reach: ordering it would write
 * down through the whole of RAM, so the console refuses it. */
int bare_arch_irqstack_limited(void)
{
    uint32_t limit;
    __asm volatile("mrs %0, msplim" : "=r"(limit));
    return limit != 0u;
}

/* Faults ordered from the console. 0: a read of an address no bus answers; 1: an instruction
 * the core cannot decode (the permanently undefined UDF); 2: an endless loop with interrupts
 * masked, which only the watchdog can end; 3: an interrupt that overflows its stack. */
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
        __asm volatile(".inst.n 0xdeff");
        break;
    case 3:
        ((arm_isr_t *)(uintptr_t)ARM_PPB(M33_VTOR_OFFSET))[16] = irq_overflow_handler;
        *(volatile uint8_t *)(uintptr_t)(PPB_BASE + 0xE400u) = 0xFFu;
        ARM_PPB(M33_NVIC_ISER0_OFFSET) = 1u;
        ARM_PPB(0xE200u) = 1u;
        arm_dsb();
        arm_isb();
        break;
    default:
        arm_cpsid();
        for (;;)
            arm_nop();
    }
}
