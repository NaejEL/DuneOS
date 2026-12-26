/*
 * an5xx.c — the chip half of the scheduler port on QEMU's MPS2 AN505 and AN521 (SPEC-SCHED-02 B2). It does
 * for QEMU what arch/rp2350/sched does for the chip, with the devices the machines have:
 *
 *   clock      the FPGAIO counter at 1 MHz (PRESCALE 24 on the 25 MHz clock), 32 bits; the port keeps the
 *              high bits by watching its top bit (needs a read every 2^31 us: tests only)
 *   timer      this core's SysTick, one shot, in chunks of at most 2^24 ticks
 *   directed   MHU0 of the SSE-200: CPUxINTR_SET raises IRQ 6 on core x; the handler clears it, then calls
 *   interrupt  the core
 *   lock       arch/rp2350/sched/dsched_ticket_lock.c, the chip's own
 *
 * QEMU proves the logic of all this on real parallel threads; it does not prove memory order, EXTEXCLALL,
 * MTIME or doorbell behaviour, or any time.
 */
#include <stdatomic.h>
#include <stdint.h>

#include "duneos/dsched.h"
#include "dsched_armv8m.h"

#define R(a) (*(volatile uint32_t *)(uintptr_t)(a))

#define FPGAIO          0x40302000u
#define FPGAIO_COUNTER  (FPGAIO + 0x18u)
#define FPGAIO_PRESCALE (FPGAIO + 0x1Cu)
#define MHU0            0x40003000u
#define MHU_SET(c)      (MHU0 + 0x04u + 0x10u * (c))
#define MHU_CLR(c)      (MHU0 + 0x08u + 0x10u * (c))
#define SYSCTL          0x50021000u
#define SYSCTL_INITSVTOR1 (SYSCTL + 0x114u)
#define SYSCTL_CPUWAIT    (SYSCTL + 0x118u)

#define IRQ_MHU0        6u
#define SYSTICK_HZ_MHZ  25u
#define SYSTICK_MAX     0x00FFFFFFu
#define SYST_CSR        0x0010u
#define SYST_RVR        0x0014u
#define SYST_CVR        0x0018u

/* --- Clock --------------------------------------------------------------------------------------------- */

static _Atomic uint32_t g_half;

uint64_t dsched_port_now_us(void)
{
    for (;;) {
        uint32_t h = atomic_load_explicit(&g_half, memory_order_acquire);
        uint32_t lo = R(FPGAIO_COUNTER);
        if ((h & 1u) != (lo >> 31)) {
            if (!atomic_compare_exchange_strong_explicit(&g_half, &h, h + 1u, memory_order_acq_rel,
                                                         memory_order_acquire)) {
                continue;
            }
            h++;
        }
        return ((uint64_t)h << 31) | (lo & 0x7FFFFFFFu);
    }
}

void qemu_clock_init(void)
{
    R(FPGAIO_PRESCALE) = 24u;
}

void qemu_clock_set(uint64_t now_us)
{
    uint64_t now = dsched_port_now_us();
    if (now_us < now) {
        dsched_port_panic("the clock was set back");
    }
    uint32_t h = (uint32_t)(now_us >> 31);
    R(FPGAIO_COUNTER) = ((h & 1u) << 31) | (uint32_t)(now_us & 0x7FFFFFFFu);
    atomic_store_explicit(&g_half, h, memory_order_release);
}

/* --- Timer: SysTick, one shot ------------------------------------------------------------------------------ */

static volatile uint64_t g_deadline[DSCHED_NUM_CORES];

static void systick_program(uint64_t deadline)
{
    uint64_t now = dsched_port_now_us();
    uint64_t left_us = deadline > now ? deadline - now : 0u;
    uint64_t ticks = left_us * SYSTICK_HZ_MHZ;
    if (ticks > SYSTICK_MAX) {
        ticks = SYSTICK_MAX;
    }
    if (ticks == 0u) {
        ticks = 1u;
    }
    DSCHED_ARM_SCS(SYST_CSR) = 0u;
    DSCHED_ARM_SCS(SYST_RVR) = (uint32_t)ticks;
    DSCHED_ARM_SCS(SYST_CVR) = 0u;
    DSCHED_ARM_SCS(SYST_CSR) = 7u;
}

void dsched_port_timer_arm(uint64_t deadline_us)
{
    dsched_irq_t s = dsched_port_irq_off();
    unsigned c = dsched_port_core_id();
    DSCHED_ARM_SCS(SYST_CSR) = 0u;
    DSCHED_ARM_SCS(DSCHED_ARM_ICSR) = 1u << 25;
    g_deadline[c] = deadline_us;
    if (deadline_us != UINT64_MAX) {
        systick_program(deadline_us);
    }
    dsched_port_irq_restore(s);
}

void SysTick_Handler(void)
{
    unsigned c = dsched_port_core_id();
    DSCHED_ARM_SCS(SYST_CSR) = 0u;
    uint64_t deadline = g_deadline[c];
    if (deadline == UINT64_MAX) {
        return;
    }
    if (dsched_port_now_us() < deadline) {
        systick_program(deadline);
        return;
    }
    g_deadline[c] = UINT64_MAX;
    dsched_irq_t s = dsched_port_irq_off();
    dsched_on_timer();
    dsched_port_irq_restore(s);
}

/* --- Directed interrupt: MHU0 ------------------------------------------------------------------------------- */

#if DSCHED_NUM_CORES > 1
void dsched_port_ipi(unsigned core)
{
    R(MHU_SET(core)) = 1u;
    __asm__ volatile("dsb" : : : "memory");
}

void Mhu0_Handler(void)
{
    unsigned c = dsched_port_core_id();
    R(MHU_CLR(c)) = 0xFu;
    dsched_irq_t s = dsched_port_irq_off();
    dsched_on_ipi();
    dsched_port_irq_restore(s);
}
#endif

/* --- Cores --------------------------------------------------------------------------------------------------- */

void qemu_core_irqs(void)
{
#if DSCHED_NUM_CORES > 1
    dsched_arm_irq_enable(IRQ_MHU0, DSCHED_ARM_PRIO_IRQ);
#endif
    DSCHED_ARM_SCS8(DSCHED_ARM_SHPR_BASE + (15u - 4u)) = DSCHED_ARM_PRIO_IRQ;
}

#if DSCHED_NUM_CORES > 1
void qemu_release_core1(const void *vectors1)
{
    R(SYSCTL_INITSVTOR1) = (uint32_t)(uintptr_t)vectors1;
    R(SYSCTL_CPUWAIT) = 0u;
}
#endif
