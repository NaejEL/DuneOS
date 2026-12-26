/*
 * dsched_armv8m.h — what the Arm half of the scheduler port offers to the code that starts a core, and what it
 * expects from the chip half. Addresses are the architecture's System Control Space (Armv8-M ARM, B3.x
 * "System address map"), the same on every Armv8-M Mainline core.
 */
#ifndef DUNEOS_DSCHED_ARMV8M_H
#define DUNEOS_DSCHED_ARMV8M_H

#include <stdbool.h>
#include <stdint.h>

#define DSCHED_ARM_SCS(off)   (*(volatile uint32_t *)(uintptr_t)(0xE000E000u + (off)))
#define DSCHED_ARM_SCS8(off)  (*(volatile uint8_t *)(uintptr_t)(0xE000E000u + (off)))

#define DSCHED_ARM_ICSR       0x0D04u
#define DSCHED_ARM_ICSR_PENDSVSET   (1u << 28)
#define DSCHED_ARM_ICSR_ISRPENDING  (1u << 22)
#define DSCHED_ARM_VTOR       0x0D08u
#define DSCHED_ARM_CCR        0x0D14u
#define DSCHED_ARM_CCR_STKALIGN     (1u << 9)
#define DSCHED_ARM_CCR_STKOFHFNMIGN (1u << 10)
#define DSCHED_ARM_SHPR_BASE  0x0D18u   /* byte n is the priority of system handler 4 + n */
#define DSCHED_ARM_SHCSR      0x0D24u
#define DSCHED_ARM_CFSR       0x0D28u
#define DSCHED_ARM_CFSR_STKOF       (1u << 20)   /* UFSR.STKOF, bit 4 of UFSR */
#define DSCHED_ARM_HFSR       0x0D2Cu
#define DSCHED_ARM_CPACR      0x0D88u
#define DSCHED_ARM_FPCCR      0x0F34u
#define DSCHED_ARM_FPCCR_ASPEN      (1u << 31)
#define DSCHED_ARM_FPCCR_LSPEN      (1u << 30)
#define DSCHED_ARM_NVIC_ISER  0x0100u
#define DSCHED_ARM_NVIC_ICER  0x0180u
#define DSCHED_ARM_NVIC_ISPR  0x0200u
#define DSCHED_ARM_NVIC_IPR   0x0400u   /* byte n is the priority of interrupt n */

/* Priorities (the chip implements the top bits only): faults above the interrupts of the port above PendSV. */
#define DSCHED_ARM_PRIO_FAULT    0x00u
#define DSCHED_ARM_PRIO_IRQ      0xFFu
#define DSCHED_ARM_PRIO_PENDSV   0xFFu

/* The guard words at the bottom of every task stack (lib/sched/dsched.c GUARD_WORDS * 4), and the room the
 * switch needs below a task's stack pointer: PSPLIM, r4-r11, EXC_RETURN and s16-s31 (26 words, rounded). */
#ifdef DSCHED_STACK_GUARD_BYTES
#define DSCHED_ARM_GUARD_BYTES   DSCHED_STACK_GUARD_BYTES
#else
#define DSCHED_ARM_GUARD_BYTES   16u
#endif
#define DSCHED_ARM_SWITCH_RESERVE 112u
#define DSCHED_ARM_STACK_LIMIT_OFFSET (DSCHED_ARM_GUARD_BYTES + DSCHED_ARM_SWITCH_RESERVE)

/* Called once on every core, with interrupts masked, before dsched_start(): priorities, lazy FPU stacking off,
 * the fault handlers on, the first-entry flag. `msplim` is the lowest address of this core's interrupt stack
 * (0 = no limit). The vector table and the FPU access are the caller's (they depend on the image). */
void dsched_arm_core_init(unsigned core, uint32_t msplim);

/* Prints, through `print`, the registers of this core that the port's rules depend on (the image calls it once per
 * core before any test). */
void dsched_arm_describe(unsigned core, void (*print)(const char *fmt, ...));

/* Interrupt control for the chip half. */
void dsched_arm_irq_enable(unsigned irq, uint8_t priority);

/* The switch handler: the image's vector table names it for PendSV (entry 14), on every core. */
void PendSV_Handler(void);

/* TEMPORARY (SCHED-02, until the core has dsched_stack_fault()): a fault handler that finds UFSR.STKOF set while
 * a task was running with interrupts on calls this first. It poisons the first guard word of the current task's
 * stack, which the core's next switch reads as an overflow, pends that switch, clears the flag and returns
 * true: the handler then returns and the task never resumes (its frame was not saved). false: not ours. */
bool dsched_arm_stack_fault(uint32_t exc_return);
#endif
