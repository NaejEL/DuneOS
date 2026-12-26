#include "arm_cpu.h"

extern void Reset_Handler(void);

static void hang(void)
{
    for (;;)
        arm_nop();
}

/* What the boot ROM reads at the start of an image in flash: a stack and the reset handler, which copies the
 * real table (arm_vectors.c) to RAM before anything can fault. */
__attribute__((section(".flash_vectors"), used))
const arm_isr_t arm_flash_vectors[4] = { (arm_isr_t)&__stack_top_core0, Reset_Handler, hang, hang };
