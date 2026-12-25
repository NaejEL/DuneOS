#include "arm_cpu.h"

#define ACTLR_EXTEXCLALL (1u << 29)
#define CPACR_CP10_CP11_FULL (0xfu << 20)
#define SHCSR_MEM_BUS_USAGE_FAULT_ENABLE ((1u << 16) | (1u << 17) | (1u << 18))

void arm_core_init(arm_isr_t *vectors)
{
    /* A debugger can enter here with the limit of a previous run still set, as the pico-sdk's own start-up knows. */
    __asm volatile("msr msplim, %0" : : "r"(0u));
    ARM_PPB(M33_VTOR_OFFSET) = (uint32_t)(uintptr_t)vectors;
    ARM_PPB(M33_ACTLR_OFFSET) |= ACTLR_EXTEXCLALL;
    ARM_PPB(M33_CPACR_OFFSET) |= CPACR_CP10_CP11_FULL;
    ARM_PPB(M33_SHCSR_OFFSET) |= SHCSR_MEM_BUS_USAGE_FAULT_ENABLE;
    arm_dsb();
    arm_isb();
}
