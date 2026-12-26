/*
 * board_port.h — how each architecture sets up its two cores and starts core 1, for the three main files of a board
 * session. BOARD_CORE1_SETUP runs on core 1 itself.
 */
#ifndef DUNEOS_BOARD_PORT_H
#define DUNEOS_BOARD_PORT_H

#include <stdint.h>

#include "dsched_rp2350.h"

void dsched_rp2350_install_vectors(void (**table)(void));

#define INTERRUPT_STACK 4096u

#ifdef __riscv
#include "rv_cpu.h"
#include "dsched_riscv.h"

static void core_setup(unsigned core, uint32_t stack_top)
{
    dsched_riscv_core_init(core, stack_top - INTERRUPT_STACK, stack_top);
    dsched_rp2350_core_irqs();
}

#define BOARD_IRQS_ON()  rv_irqs_on()
#define BOARD_CORE0_SETUP()                                                 \
    do {                                                                    \
        rv_irqs_off();                                                      \
        dsched_rp2350_install_vectors(rv_irq_table);                        \
        core_setup(0u, (uint32_t)(uintptr_t)&__stack_top_core0);            \
    } while (0)
#define BOARD_CORE1_SETUP() core_setup(1u, (uint32_t)(uintptr_t)&__stack_top_core1)
/* The boot ROM writes its first argument to mtvec. */
#define BOARD_START_CORE1(entry)                                                                            \
    dsched_rp2350_start_core1((uint32_t)(uintptr_t)rv_vectors, (uint32_t)(uintptr_t)&__stack_top_core1,     \
                              (uint32_t)(uintptr_t)(entry))

#else
#include "arm_cpu.h"
#include "dsched_armv8m.h"

static void core_setup(unsigned core, arm_isr_t *vectors, uint32_t stack_top)
{
    arm_core_init(vectors);
    dsched_arm_core_init(core, stack_top - INTERRUPT_STACK + 32u);
    dsched_rp2350_core_irqs();
}

#define BOARD_IRQS_ON()  arm_cpsie()
#define BOARD_CORE0_SETUP()                                                                   \
    do {                                                                                      \
        arm_cpsid();                                                                          \
        dsched_rp2350_install_vectors((void (**)(void))__vectors_core0);                      \
        for (unsigned i = 0; i < ARM_VECTOR_COUNT; i++) {                                     \
            __vectors_core1[i] = __vectors_core0[i];                                          \
        }                                                                                     \
        __vectors_core1[0] = (arm_isr_t)&__stack_top_core1;                                   \
        core_setup(0u, __vectors_core0, (uint32_t)(uintptr_t)&__stack_top_core0);             \
    } while (0)
#define BOARD_CORE1_SETUP() core_setup(1u, __vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1)
#define BOARD_START_CORE1(entry)                                                                                \
    dsched_rp2350_start_core1((uint32_t)(uintptr_t)__vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1,    \
                              (uint32_t)(uintptr_t)(entry) | 1u)
#endif

#endif
