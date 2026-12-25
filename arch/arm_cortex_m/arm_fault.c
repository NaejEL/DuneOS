#include "arm_cpu.h"

#include "hardware/regs/sio.h"

void arm_fault_c(const uint32_t *frame, uint32_t exc_return, uint32_t ipsr)
{
    arm_fault_t f;
    f.core = *(volatile uint32_t *)(uintptr_t)(SIO_BASE + SIO_CPUID_OFFSET);
    f.exc = ipsr & 0x1ffu;
    for (unsigned i = 0; i < 8; i++)
        f.r[i] = frame[i];
    f.r[8] = (uint32_t)(uintptr_t)frame;
    f.cfsr = ARM_PPB(M33_CFSR_OFFSET);
    f.hfsr = ARM_PPB(M33_HFSR_OFFSET);
    f.mmfar = ARM_PPB(M33_MMFAR_OFFSET);
    f.bfar = ARM_PPB(M33_BFAR_OFFSET);
    f.exc_return = exc_return;
    arm_on_fault(&f);
}

/* EXC_RETURN bit 2 selects the stack the frame was pushed on. */
#define FAULT_STUB(name)                                  \
    __attribute__((naked)) void name(void)                \
    {                                                     \
        __asm volatile(                                   \
            "tst lr, #4\n"                                \
            "ite eq\n"                                    \
            "mrseq r0, msp\n"                             \
            "mrsne r0, psp\n"                             \
            "mov r1, lr\n"                                \
            "mrs r2, ipsr\n"                              \
            "b arm_fault_c\n");                           \
    }

FAULT_STUB(NMI_Handler)
FAULT_STUB(HardFault_Handler)
FAULT_STUB(MemManage_Handler)
FAULT_STUB(BusFault_Handler)
FAULT_STUB(UsageFault_Handler)
FAULT_STUB(SecureFault_Handler)
FAULT_STUB(Unexpected_Handler)
