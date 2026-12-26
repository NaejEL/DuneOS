/*
 * dsched_riscv.h — what the RISC-V half of the scheduler port offers to the code that starts a core, and what it
 * expects from the chip half. Everything but the chip half is the standard machine mode of the privileged ISA.
 */
#ifndef DUNEOS_DSCHED_RISCV_H
#define DUNEOS_DSCHED_RISCV_H

/* A saved frame, in bytes from its start. LIMIT is the task's lowest usable stack address. */
#define DSCHED_RV_F_RA       0
#define DSCHED_RV_F_T0       4
#define DSCHED_RV_F_T1       8
#define DSCHED_RV_F_T2      12
#define DSCHED_RV_F_T3      16
#define DSCHED_RV_F_T4      20
#define DSCHED_RV_F_T5      24
#define DSCHED_RV_F_T6      28
#define DSCHED_RV_F_A0      32   /* a0 to a7 */
#define DSCHED_RV_F_S0      64   /* s0 to s11 */
#define DSCHED_RV_F_MEPC   112
#define DSCHED_RV_F_MSTATUS 116
#define DSCHED_RV_F_LIMIT  120
#define DSCHED_RV_FRAME    128

/* dsched_riscv_cpu_t, as the assembler reads it. */
#define DSCHED_RV_C_T0       0
#define DSCHED_RV_C_T1       4
#define DSCHED_RV_C_LIMIT    8
#define DSCHED_RV_C_IRQ_SP  12

/* The write-protected zone under a task's limit, and under each interrupt stack: a power of two for PMP. Frames that
 * leave more than this untouched can step over it: the check at the next trap and the guard words are then left. */
#define DSCHED_RV_GUARD     64

/* cm.push stores up to 13 registers below sp before it moves sp. */
#define DSCHED_RV_PUSH_MAX  64

#ifndef __ASSEMBLER__
#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_port_arch.h"

typedef struct {
    uint32_t t0, t1;          /* two registers of the interrupted code, until its frame is written */
    uint32_t limit;           /* of the running task; 0 before the first one */
    uint32_t irq_sp;          /* where handlers run; 0 before the first task: on the interrupted stack */
    uint32_t irq_top;
    uint32_t first;           /* no task has run on this core yet */
    uint32_t reserved[2];
} dsched_riscv_cpu_t;

/* Called once on every core, with interrupts masked, before dsched_start(): trap vectors, stack guards, interrupt
 * sources. The interrupt stack must be aligned to DSCHED_RV_GUARD at its lowest address. */
void dsched_riscv_core_init(unsigned core, uint32_t irq_stack_bottom, uint32_t irq_stack_top);

/* Prints the registers of this core that the port's rules depend on. */
void dsched_riscv_describe(unsigned core, void (*print)(const char *fmt, ...));

/* The trap vectors of the port (mtvec, vectored). */
void dsched_riscv_vectors(void);

/* --- The chip half --------------------------------------------------------------------------------------- */

/* Clears and enables this core's interrupt sources, all at the lowest priority. */
void dsched_riscv_irq_init(void);
/* Raises the interrupt that means "switch" on this core; taken as soon as interrupts are on. */
void dsched_riscv_pend_switch(void);
/* Runs the handler of every pending interrupt, with interrupts masked; true when a switch was among them. */
bool dsched_riscv_dispatch(void);
/* Makes PMP regions 0 (task stack) and 1 (interrupt stack) read-only for machine mode, without locking them. */
void dsched_riscv_guard_on(void);

/* --- The image -------------------------------------------------------------------------------------------- */

/* Entered by a jump, with every register as the faulting code had it but mscratch: 0 if a handler was running. */
void dsched_riscv_fatal(void);
/* Prints or keeps the text of a panic. The default does nothing. */
void dsched_riscv_report(const char *why);
#endif
#endif
