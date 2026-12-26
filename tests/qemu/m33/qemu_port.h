/* What the conformance and stack-fault images need of the machine: the Cortex-M33 ones (an505, an521). Included once
 * per image: it defines the fault handlers. */
#include <stdio.h>

#include "dsched_armv8m.h"
#include "semihost.h"

extern uint32_t __stack_bottom_core0, __stack_bottom_core1;
const void *qemu_vectors1(void);
void qemu_clock_init(void);
void qemu_core_irqs(void);
void qemu_release_core1(const void *vectors1);
void qemu_libc_init(void);
void qemu_stack_report(void);

void fault_c(uint32_t exc_return, const uint32_t *frame, uint32_t ipsr)
{
    if (dsched_arm_stack_fault(exc_return)) {
        return;
    }
    char b[120];
    snprintf(b, sizeof b, "FAULT ipsr=%u exc_return=%08x cfsr=%08x pc=%08x lr=%08x\n", (unsigned)ipsr,
             (unsigned)exc_return, (unsigned)DSCHED_ARM_SCS(DSCHED_ARM_CFSR), (unsigned)frame[6], (unsigned)frame[5]);
    sh_puts(b);
    sh_exit(2);
}

void Unexpected_Handler(void)
{
    sh_puts("FAULT: an unexpected interrupt\n");
    sh_exit(2);
}

static inline void qemu_core_setup(unsigned core)
{
    uint32_t bottom = core == 0u ? (uint32_t)(uintptr_t)&__stack_bottom_core0 : (uint32_t)(uintptr_t)&__stack_bottom_core1;
    dsched_arm_core_init(core, bottom + 32u);
    qemu_core_irqs();
}

#define qemu_start_core1() qemu_release_core1(qemu_vectors1())
#define qemu_irqs_on()     __asm__ volatile("cpsie i")
