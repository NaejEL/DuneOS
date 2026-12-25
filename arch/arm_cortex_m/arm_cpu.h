#pragma once
/* The Cortex-M33 core registers and instructions, for both cores. The addresses are the
 * pico-sdk's generated `m33.h` (a register map, not code), offsets of the PPB at 0xE0000000. */
#include <stdint.h>

#include "hardware/regs/addressmap.h"
#include "hardware/regs/m33.h"

#define ARM_PPB(off) (*(volatile uint32_t *)(uintptr_t)(PPB_BASE + (off)))

static inline void arm_cpsid(void) { __asm volatile("cpsid i" ::: "memory"); }
static inline void arm_cpsie(void) { __asm volatile("cpsie i" ::: "memory"); }
static inline void arm_dsb(void) { __asm volatile("dsb" ::: "memory"); }
static inline void arm_isb(void) { __asm volatile("isb" ::: "memory"); }
static inline void arm_wfi(void) { __asm volatile("wfi" ::: "memory"); }
static inline void arm_nop(void) { __asm volatile("nop"); }

#define ARM_VECTOR_COUNT (16u + 52u)

typedef void (*arm_isr_t)(void);

/* The table of core 0 sits at the start of the image (linker script); core 1 has its own. */
extern arm_isr_t __vectors_core0[ARM_VECTOR_COUNT];
extern arm_isr_t __vectors_core1[ARM_VECTOR_COUNT];
extern uint32_t __stack_top_core0;
extern uint32_t __stack_top_core1;

/* Every core runs this once, before anything uses an atomic between cores, a float, or an
 * interrupt: vector table, EXTEXCLALL (§3.7.5 ACTLR bit 29: exclusives reach SRAM through the
 * bus monitor), and CP10/CP11 full access for the single-precision FPU. */
void arm_core_init(arm_isr_t *vectors);

typedef struct {
    uint32_t core;
    uint32_t exc;          /* IPSR: 3 HardFault, 4 MemManage, 5 BusFault, 6 UsageFault, 7 SecureFault, 2 NMI */
    uint32_t r[9];         /* r0-r3, r12, lr, pc, xpsr, and the stack pointer the frame was found at */
    uint32_t cfsr;
    uint32_t hfsr;
    uint32_t mmfar;
    uint32_t bfar;
    uint32_t exc_return;
} arm_fault_t;

/* Provided by the image: records the fault and goes on to the reporter. Never returns. */
void arm_on_fault(const arm_fault_t *fault) __attribute__((noreturn));
