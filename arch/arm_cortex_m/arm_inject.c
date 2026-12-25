#include "arm_cpu.h"

/* Faults ordered from the console. 0: a read of an address no bus answers; 1: an instruction
 * the core cannot decode (the permanently undefined UDF); 2: an endless loop with interrupts
 * masked, which only the watchdog can end. */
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
    default:
        arm_cpsid();
        for (;;)
            arm_nop();
    }
}
