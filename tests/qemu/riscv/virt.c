/*
 * virt.c — what arch/rp2350/sched and dsched_rp2350_riscv.c do for the chip, with the devices of QEMU's `virt`:
 *
 *   clock, timer   the CLINT's mtime (10 MHz, one for all) and mtimecmp
 *   directed       the CLINT's msip
 *   switch         mip.SSIP, the supervisor software interrupt: a core raises it for itself with a CSR write, as it
 *                  forces an interrupt line on Hazard3
 *   stack guards   PMP entries that Smepmp applies to machine mode and leaves writable, in place of Hazard3's PMPCFGM0
 *
 * QEMU proves the logic on real parallel threads. It has no Xh3irq, no doorbell and no MTIMECMP of the SIO, and shows
 * neither memory order nor any time.
 */
#include <stdint.h>

#include "duneos/dsched.h"
#include "dsched_riscv.h"
#include "semihost.h"
#include "virt.h"

#define R(a)        (*(volatile uint32_t *)(uintptr_t)(a))
#define CLINT       0x02000000u
#define MSIP(h)     (CLINT + 4u * (h))
#define MTIMECMP(h) (CLINT + 0x4000u + 8u * (h))
#define MTIME       (CLINT + 0xBFF8u)
#define TICKS_PER_US 10u

#define MIP_SSIP (1u << 1)
#define MIP_MSIP (1u << 3)
#define MIP_MTIP (1u << 7)

uint64_t dsched_port_now_us(void)
{
    uint32_t hi = R(MTIME + 4u);
    for (;;) {
        uint32_t lo = R(MTIME);
        uint32_t hi2 = R(MTIME + 4u);
        if (hi2 == hi) {
            return (((uint64_t)hi << 32) | lo) / TICKS_PER_US;
        }
        hi = hi2;
    }
}

/* Upwards only: no reader may see a value between the two writes that is behind the old one. */
void qemu_clock_set(uint64_t now_us)
{
    uint64_t ticks = now_us * TICKS_PER_US;
    if (now_us < dsched_port_now_us()) {
        dsched_port_panic("the clock was set back");
    }
    R(MTIME + 4u) = (uint32_t)(ticks >> 32);
    R(MTIME) = (uint32_t)ticks;
}

static volatile uint64_t g_deadline[DSCHED_NUM_CORES];

static void cmp_write(unsigned c, uint64_t deadline_us)
{
    uint64_t ticks = deadline_us > UINT64_MAX / TICKS_PER_US ? UINT64_MAX : deadline_us * TICKS_PER_US;
    R(MTIMECMP(c)) = 0xFFFFFFFFu;
    R(MTIMECMP(c) + 4u) = (uint32_t)(ticks >> 32);
    R(MTIMECMP(c)) = (uint32_t)ticks;
}

void dsched_port_timer_arm(uint64_t deadline_us)
{
    dsched_irq_t s = dsched_port_irq_off();
    unsigned c = dsched_port_core_id();
    g_deadline[c] = deadline_us;
    cmp_write(c, deadline_us);
    dsched_port_irq_restore(s);
}

static void timer_irq(void)
{
    unsigned c = dsched_port_core_id();
    if (g_deadline[c] == UINT64_MAX || dsched_port_now_us() < g_deadline[c]) {
        return;
    }
    g_deadline[c] = UINT64_MAX;
    cmp_write(c, UINT64_MAX);
    dsched_on_timer();
}

#if DSCHED_NUM_CORES > 1
void dsched_port_ipi(unsigned core)
{
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    R(MSIP(core)) = 1u;
}

static void ipi_irq(void)
{
    R(MSIP(dsched_port_core_id())) = 0u;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    dsched_on_ipi();
}
#else
static void ipi_irq(void)
{
}
#endif

void dsched_riscv_irq_init(void)
{
    cmp_write(dsched_port_core_id(), UINT64_MAX);
    __asm__ volatile("csrw mie, %0" : : "r"(MIP_SSIP | MIP_MSIP | MIP_MTIP));
}

void dsched_riscv_pend_switch(void)
{
    __asm__ volatile("csrs mip, %0" : : "r"(MIP_SSIP) : "memory");
}

bool dsched_riscv_dispatch(void)
{
    bool wanted = false;
    for (;;) {
        uint32_t mip;
        __asm__ volatile("csrr %0, mip" : "=r"(mip) : : "memory");
        if (mip & MIP_MSIP) {
            ipi_irq();
        } else if (mip & MIP_MTIP) {
            timer_irq();
        } else if (mip & MIP_SSIP) {
            __asm__ volatile("csrc mip, %0" : : "r"(MIP_SSIP) : "memory");
            wanted = true;
        } else {
            return wanted;
        }
    }
}

/* mseccfg.MML makes the entries bind machine mode, mseccfg.RLB leaves them writable. Under MML code runs only from an
 * executable entry: number 2 covers the first megabyte, where virt.ld puts it. (With RLB alone, QEMU 9.2 does not apply
 * a locked entry to machine mode.) */
void dsched_riscv_guard_on(void)
{
    __asm__ volatile("csrw 0x747, 4");
    __asm__ volatile("csrw pmpaddr2, %0" : : "r"((0x80000000u >> 2) | (0x100000u / 8u - 1u)));
    __asm__ volatile("csrw pmpcfg0, %0" : : "r"(0x9D9999u));
    __asm__ volatile("csrw 0x747, 5");
}

/* --- Start --------------------------------------------------------------------------------------------------- */

extern uint32_t __bss_start, __bss_end;
extern uint32_t __stack_bottom_core0, __stack_bottom_core1, __stack_top_core0, __stack_top_core1;
void rv_vectors(void);

/* In .data: core 1 waits on it while core 0 clears .bss. */
volatile uint32_t qemu_core1_go = 0u;

#define PAINT 0xA5A5A5A5u

static void paint(uint32_t *bottom)
{
    uint32_t sp;
    __asm__ volatile("mv %0, sp" : "=r"(sp));
    for (uint32_t *p = bottom; (uintptr_t)p + 128u < sp; p++) {
        *p = PAINT;
    }
}

void qemu_start(unsigned core)
{
    if (core == 0u) {
        for (uint32_t *d = &__bss_start; d < &__bss_end; d++) {
            *d = 0u;
        }
        paint(&__stack_bottom_core0);
    } else {
        while (core >= DSCHED_NUM_CORES || qemu_core1_go == 0u) {
        }
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        paint(&__stack_bottom_core1);
    }
    qemu_main(core);
}

void qemu_core_setup(unsigned core)
{
    if (core == 0u) {
        dsched_riscv_core_init(0u, (uint32_t)(uintptr_t)&__stack_bottom_core0, (uint32_t)(uintptr_t)&__stack_top_core0);
    } else {
        dsched_riscv_core_init(1u, (uint32_t)(uintptr_t)&__stack_bottom_core1, (uint32_t)(uintptr_t)&__stack_top_core1);
    }
}

void qemu_start_core1(void)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    qemu_core1_go = 1u;
}

/* --- Stopping ------------------------------------------------------------------------------------------------- */

void dsched_riscv_report(const char *why)
{
    sh_puts("PANIC: ");
    sh_puts(why);
    sh_puts("\n");
    sh_exit(5);
}

static unsigned put(char *b, unsigned n, const char *tag, uint32_t v, unsigned base)
{
    char d[12];
    unsigned k = 0;
    while (*tag != 0) {
        b[n++] = *tag++;
    }
    do {
        d[k++] = "0123456789abcdef"[v % base];
        v /= base;
    } while (v != 0u);
    while (k != 0u) {
        b[n++] = d[--k];
    }
    return n;
}

void rv_on_fault(const rv_fault_t *f)
{
    char b[160];
    unsigned n = put(b, 0u, "FAULT hart ", f->hart, 10u);
    n = put(b, n, " mcause ", f->mcause, 16u);
    n = put(b, n, " mepc ", f->mepc, 16u);
    n = put(b, n, " ra ", f->x[1], 16u);
    n = put(b, n, " sp ", f->x[2], 16u);
    n = put(b, n, " mstatus ", f->mstatus, 16u);
    b[n++] = '\n';
    b[n] = 0;
    sh_puts(b);
    sh_exit(2);
}

static uint32_t high_water(const uint32_t *bottom, const uint32_t *top)
{
    /* The guard at the bottom is never written: reading it is allowed. */
    const uint32_t *p = bottom;
    while (p < top && *p == PAINT) {
        p++;
    }
    return (uint32_t)((const uint8_t *)top - (const uint8_t *)p);
}

void qemu_stack_report(void)
{
    char b[96];
    unsigned n = put(b, 0u, "interrupt stack bytes used, core 0: ", high_water(&__stack_bottom_core0, &__stack_top_core0), 10u);
#if DSCHED_NUM_CORES > 1
    n = put(b, n, ", core 1: ", high_water(&__stack_bottom_core1, &__stack_top_core1), 10u);
#endif
    b[n++] = '\n';
    b[n] = 0;
    sh_puts(b);
}
