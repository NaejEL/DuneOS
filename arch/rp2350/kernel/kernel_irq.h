#pragma once
/* Peripheral interrupts of the kernel image: all on core 0, at the scheduler's one priority (ADR 088). */
#include "hardware/irq.h"

/* The instruction set's half (dsched_rp2350_arm.c, dsched_rp2350_riscv.c). */
void dsched_arch_irq_enable(unsigned irq);

/* On core 0. */
static inline void kernel_irq_attach(unsigned irq, void (*handler)(void))
{
    irq_set_exclusive_handler(irq, handler);
    dsched_arch_irq_enable(irq);
}

/* On core 0, before the scheduler starts: the interrupt all GPIOs share. */
void kernel_gpio_irq_start(void);
