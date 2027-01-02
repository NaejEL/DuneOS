/*
 * dsched_xtensa.h — what the Xtensa half of the scheduler port offers to the code that starts a core, and what it
 * expects from the chip half and from the image. Written for XEA2 with 64 address registers.
 */
#ifndef DUNEOS_DSCHED_XTENSA_H
#define DUNEOS_DSCHED_XTENSA_H

/* A saved frame, in bytes from its start. It ends 16 bytes below the task's stack pointer, under the area where the
 * window overflow handlers save the caller's a0 to a3. */
#define DSCHED_XT_F_A(n)      (4 * (n))
#define DSCHED_XT_F_PC        64
#define DSCHED_XT_F_PS        68
#define DSCHED_XT_F_SAR       72
#define DSCHED_XT_F_LBEG      76
#define DSCHED_XT_F_LEND      80
#define DSCHED_XT_F_LCOUNT    84
#define DSCHED_XT_F_BR        88
#define DSCHED_XT_F_SCOMPARE1 92
#define DSCHED_XT_F_ACCLO     96
#define DSCHED_XT_F_ACCHI     100
#define DSCHED_XT_F_CPENABLE  104
#define DSCHED_XT_F_M(n)      (108 + 4 * (n))   /* from here on: only when the task is switched out */
#define DSCHED_XT_F_THREADPTR 124
#define DSCHED_XT_F_LIMIT     128
#define DSCHED_XT_FRAME       144

/* Below the frame of a task that used them: the FPU's registers, then the vector unit's. */
#define DSCHED_XT_CP_FPU      0
#define DSCHED_XT_CP_PIE      3
#define DSCHED_XT_FPU_BYTES   80
#define DSCHED_XT_PIE_BYTES   208

/* dsched_xtensa_cpu_t, as the assembler reads it. */
#define DSCHED_XT_C_A2        0
#define DSCHED_XT_C_A3        4
#define DSCHED_XT_C_LIMIT     8
#define DSCHED_XT_C_IRQ_SP    12
#define DSCHED_XT_C_IRQ_TOP   16
#define DSCHED_XT_C_FATAL_SP  20
#define DSCHED_XT_C_STAMP     28
#define DSCHED_XT_C_FAULT     32

/* dsched_xtensa_fault_t */
#define DSCHED_XT_X_KIND      0
#define DSCHED_XT_X_PC        4
#define DSCHED_XT_X_PS        8
#define DSCHED_XT_X_CAUSE     12
#define DSCHED_XT_X_VADDR     16
#define DSCHED_XT_X_WINDOWBASE  20
#define DSCHED_XT_X_WINDOWSTART 24
#define DSCHED_XT_X_A0        28
#define DSCHED_XT_X_AR        32

/* What stopped the core: an interrupt level, or an exception of a task, of a handler, inside an exception. */
#define DSCHED_XT_KIND_USER   8
#define DSCHED_XT_KIND_KERNEL 9
#define DSCHED_XT_KIND_DOUBLE 10

/* The write watchpoint under a task's limit, and under each interrupt stack: 64 bytes is the most one register pair
 * covers. A frame that steps over it is found at the next interrupt, or by the guard words. */
#define DSCHED_XT_GUARD       64

/* The software interrupt that means "switch": level 1, like every interrupt that calls the core. */
#define DSCHED_XT_INT_SWITCH  7
#define DSCHED_XT_LEVEL1_MASK 0x000637FF

#ifndef __ASSEMBLER__
#include <stdbool.h>
#include <stdint.h>

#include "duneos/dsched_port_arch.h"

#ifndef DSCHED_XTENSA_CHAIN
typedef struct {
    uint32_t kind, pc, ps, cause, vaddr;
    uint32_t windowbase, windowstart;
    uint32_t a0;
    uint32_t ar[64];          /* every physical register, from the interrupted window's a0 on */
} dsched_xtensa_fault_t;
#endif

typedef struct {
    uint32_t a2, a3;          /* two registers of the interrupted code, until its frame is written */
    uint32_t limit;           /* of the running task; 0 before the first one */
    uint32_t irq_sp;          /* where handlers run; 0 before the first task: under the interrupted code */
    uint32_t irq_top;
    uint32_t fatal_sp;
    uint32_t first;           /* no task has run on this core yet */
    uint32_t stamp;           /* cycles at the last interrupt's entry, in a build with DSCHED_XTENSA_STAMP */
#ifdef DSCHED_XTENSA_CHAIN
    uint32_t held;            /* the running task keeps the core: vTaskSuspendAll */
    uint32_t held_switch;     /* a switch was asked for meanwhile */
    uint32_t parked;          /* this core waits for the end of a flash write of the other */
#else
    dsched_xtensa_fault_t fault;
#endif
} dsched_xtensa_cpu_t;

typedef void (*dsched_xtensa_handler_t)(void);

/* Called once on every core, with interrupts masked, before dsched_start(): vectors, stack guards, coprocessors off.
 * The interrupt stack is aligned to 16 bytes at its top; `fatal_sp` is the top of the stack a fatal report runs on. */
void dsched_xtensa_core_init(unsigned core, uint32_t irq_stack_bottom, uint32_t irq_stack_top, uint32_t fatal_sp);

#ifdef DSCHED_XTENSA_CHAIN
/* The SDK's side: runs the handler of a line of this core, waits for an interrupt, and panics. */
void dsched_xtensa_line(unsigned line);
/* Holds the switch of this core back, for the code that turns the flash cache off; calls nest. */
void dsched_xtensa_hold(void);
void dsched_xtensa_release(void);
bool dsched_xtensa_is_held(void);
uint32_t dsched_xtensa_holds(unsigned core);      /* for a fault report */
/* Before each switch: stops the chip if the flash cannot be read, because the next task may run from it. */
void dsched_xtensa_check_switch(void);
/* The other core is about to turn the flash cache off: this one waits in internal RAM, inside the handler of the
 * directed interrupt, with its other interrupts on. */
bool dsched_xtensa_park_asked(void);
void dsched_xtensa_park(void);
/* This task's thread-local storage: takes its room under `top`, returns the new top. */
uintptr_t dsched_xtensa_tls(uintptr_t top, uint32_t *threadptr);
/* Set once the core has left the stack it started on. */
extern volatile unsigned port_uxCoreStartupDone[];
#endif

/* Prints the registers of this core that the port's rules depend on. */
void dsched_xtensa_describe(unsigned core, void (*print)(const char *fmt, ...));

/* The handler of a level-1 interrupt line, the same on every core; it runs with levels 1 to 3 masked. */
void dsched_xtensa_irq_handler(unsigned line, dsched_xtensa_handler_t fn);
/* Turns a line of this core on. */
void dsched_xtensa_irq_enable(unsigned line);

/* The vectors of the port (VECBASE). */
extern const uint8_t dsched_xtensa_vectors[];

/* --- The image -------------------------------------------------------------------------------------------- */

#ifndef DSCHED_XTENSA_CHAIN
/* An exception nothing answers, or an interrupt of level 4 to 7. Runs on the fatal stack with levels 1 to 5 masked and
 * does not return. */
void dsched_xtensa_fatal(const dsched_xtensa_fault_t *f) __attribute__((noreturn));
#endif
/* Prints or keeps the text of a panic. The default does nothing. */
void dsched_xtensa_report(const char *why);
#endif
#endif
