#include "arm_cpu.h"

#include "hardware/irq.h"

extern void Unexpected_Handler(void);

#define NVIC_ISER(n) ARM_PPB(M33_NVIC_ISER0_OFFSET + 4u * (n))
#define NVIC_ICER(n) ARM_PPB(M33_NVIC_ICER0_OFFSET + 4u * (n))

/* The few entry points the pico-sdk's clock code and TinyUSB call, on core 0's table. The
 * priority of a shared handler is not used: one handler per interrupt. */
void irq_set_exclusive_handler(uint num, irq_handler_t handler)
{
    __vectors_core0[16u + num] = (arm_isr_t)handler;
}

void irq_add_shared_handler(uint num, irq_handler_t handler, uint8_t order_priority)
{
    (void)order_priority;
    __vectors_core0[16u + num] = (arm_isr_t)handler;
}

void irq_remove_handler(uint num, irq_handler_t handler)
{
    if (__vectors_core0[16u + num] == (arm_isr_t)handler)
        __vectors_core0[16u + num] = Unexpected_Handler;
}

void irq_set_enabled(uint num, bool enabled)
{
    if (enabled)
        NVIC_ISER(num / 32u) = 1u << (num % 32u);
    else
        NVIC_ICER(num / 32u) = 1u << (num % 32u);
}
