/*
 * startup.c — vector tables and reset code of the QEMU test images (SPEC-SCHED-02 B2). Core 0 starts at
 * INITSVTOR0 (0x10000000, the start of .vectors0); core 1 is released by core 0 with its own table.
 */
#include <stdint.h>

#include "duneos/dsched.h"
#include "dsched_armv8m.h"
#include "semihost.h"

extern uint32_t __stack_top_core0, __stack_top_core1, __stack_bottom_core0, __stack_bottom_core1;
extern uint32_t __data_start, __data_end, __data_load, __bss_start, __bss_end;

void Reset_Handler(void);
void qemu_main(unsigned core) __attribute__((noreturn));
void SysTick_Handler(void);
#if DSCHED_CHIP_CORES > 1
void Mhu0_Handler(void);
#else
#define Mhu0_Handler Unexpected_Handler
#endif
void Fault_Handler(void);
void Unexpected_Handler(void);
void fault_c(uint32_t exc_return, const uint32_t *frame, uint32_t ipsr);

typedef void (*isr_t)(void);

#define VECTOR_WORDS (16u + 32u)
#define U Unexpected_Handler
#define F Fault_Handler

#define TABLE(stack)                                                                                    \
    { (isr_t)(stack), Reset_Handler, U, F, F, F, F, F, 0, 0, 0, U, U, 0, PendSV_Handler, SysTick_Handler, \
      U, U, U, U, U, U, Mhu0_Handler, U, U, U, U, U, U, U, U, U,                                         \
      U, U, U, U, U, U, U, U, U, U, U, U, U, U, U, U }

__attribute__((section(".vectors0"), used, aligned(512))) const isr_t g_vectors0[VECTOR_WORDS] = TABLE(&__stack_top_core0);
__attribute__((section(".vectors1"), used, aligned(512))) const isr_t g_vectors1[VECTOR_WORDS] = TABLE(&__stack_top_core1);

__attribute__((naked)) void Fault_Handler(void)
{
    __asm__ volatile("tst lr, #4\n\tite eq\n\tmrseq r1, msp\n\tmrsne r1, psp\n\tpush {r4, lr}\n\tmov r0, lr\n\tmrs r2, ipsr\n\tbl fault_c\n\tpop {r4, pc}\n");
}

void Reset_Handler(void)
{
    unsigned core = 0;
#if DSCHED_CHIP_CORES > 1
    core = *(volatile uint32_t *)(uintptr_t)0x5001F000u;
#endif
    if (core == 0) {
        for (uint32_t *s = &__data_load, *d = &__data_start; d < &__data_end;) {
            *d++ = *s++;
        }
        for (uint32_t *d = &__bss_start; d < &__bss_end;) {
            *d++ = 0u;
        }
    }
    {
        extern uint32_t __stack_bottom_core0, __stack_bottom_core1;
        uint32_t *p = core == 0 ? &__stack_bottom_core0 : &__stack_bottom_core1;
        uint32_t sp;
        __asm__ volatile("mov %0, sp" : "=r"(sp));
        while ((uintptr_t)p + 128u < sp) {
            *p++ = 0xA5A5A5A5u;
        }
    }
    DSCHED_ARM_SCS(DSCHED_ARM_VTOR) = (uint32_t)(uintptr_t)(core == 0 ? g_vectors0 : g_vectors1);
#ifdef __ARM_FP
    DSCHED_ARM_SCS(DSCHED_ARM_CPACR) |= 0xFu << 20;
#endif
    DSCHED_ARM_SCS(DSCHED_ARM_SHCSR) |= (1u << 16) | (1u << 17) | (1u << 18);
    __asm__ volatile("dsb\n\tisb");
    qemu_main(core);
}

const void *qemu_vectors1(void)
{
    return g_vectors1;
}

/* The deepest the interrupt stacks went: painted at reset, read back here. A figure of QEMU's run, in bytes of
 * stack (not a time), over the code of this run. */
static uint32_t high_water(const uint32_t *bottom, const uint32_t *top)
{
    const uint32_t *p = bottom;
    while (p < top && *p == 0xA5A5A5A5u) {
        p++;
    }
    return (uint32_t)((const uint8_t *)top - (const uint8_t *)p);
}

void qemu_stack_report(void)
{
    char b[80];
    unsigned n = 0;
    const char *t = "interrupt stack bytes used, core 0: ";
    while (*t) b[n++] = *t++;
    uint32_t v = high_water(&__stack_bottom_core0, &__stack_top_core0);
    char d[12]; unsigned k = 0;
    do { d[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (k) b[n++] = d[--k];
#if DSCHED_CHIP_CORES > 1
    t = ", core 1: ";
    while (*t) b[n++] = *t++;
    v = high_water(&__stack_bottom_core1, &__stack_top_core1);
    do { d[k++] = (char)('0' + v % 10u); v /= 10u; } while (v);
    while (k) b[n++] = d[--k];
#endif
    b[n++] = '\n'; b[n] = 0;
    sh_puts(b);
}
