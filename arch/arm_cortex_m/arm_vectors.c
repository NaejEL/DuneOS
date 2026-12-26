#include "arm_cpu.h"

extern void Reset_Handler(void);
extern void NMI_Handler(void);
extern void HardFault_Handler(void);
extern void MemManage_Handler(void);
extern void BusFault_Handler(void);
extern void UsageFault_Handler(void);
extern void SecureFault_Handler(void);
extern void Unexpected_Handler(void);

#define U Unexpected_Handler

/* The table the ROM reads first: initial stack pointer and reset handler. Entries 0, 2 and 3
 * are fixed; PendSV, SVC, SysTick and every interrupt belong to the scheduler port, which
 * writes its own handlers into this table (or core 1's) before it enables them. */
__attribute__((section(".vectors"), used))
arm_isr_t __vectors_core0[ARM_VECTOR_COUNT] = {
    (arm_isr_t)&__stack_top_core0, Reset_Handler, NMI_Handler, HardFault_Handler,
    MemManage_Handler, BusFault_Handler, UsageFault_Handler, SecureFault_Handler,
    0, 0, 0, U, U, 0, U, U,
    U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U,
    U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U,
    U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U,
    U, U, U, U,
};

/* Core 1's table, filled by the code that starts core 1. */
__attribute__((section(".vectors1"), used))
arm_isr_t __vectors_core1[ARM_VECTOR_COUNT];
