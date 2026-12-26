#include "rv_cpu.h"

#include "hardware/irq.h"
#include "hardware/regs/rvcsr.h"

#define CSR_STR_(x) #x
#define CSR_STR(x) CSR_STR_(x)

rv_isr_t rv_irq_table[RV_IRQ_COUNT] = { [0 ... RV_IRQ_COUNT - 1] = rv_unexpected_irq };

/* An illegal instruction, so that the reporter names it. */
void rv_unexpected_irq(void)
{
    __asm__ volatile("unimp");
}

/* The few entry points the pico-sdk's clock code and TinyUSB call. */
void irq_set_exclusive_handler(uint num, irq_handler_t handler)
{
    rv_irq_table[num] = (rv_isr_t)handler;
}

void irq_add_shared_handler(uint num, irq_handler_t handler, uint8_t order_priority)
{
    (void)order_priority;
    rv_irq_table[num] = (rv_isr_t)handler;
}

void irq_remove_handler(uint num, irq_handler_t handler)
{
    if (rv_irq_table[num] == (rv_isr_t)handler)
        rv_irq_table[num] = rv_unexpected_irq;
}

/* USB is polled, as on the Arm cores (ADR 088). */
void irq_set_enabled(uint num, bool enabled)
{
    uint32_t bit = (1u << (16u + num % 16u)) | (num / 16u);
    if (enabled && num == USBCTRL_IRQ)
        return;
    if (enabled)
        __asm__ volatile("csrs " CSR_STR(RVCSR_MEIEA_OFFSET) ", %0" : : "r"(bit));
    else
        __asm__ volatile("csrc " CSR_STR(RVCSR_MEIEA_OFFSET) ", %0" : : "r"(bit));
}
