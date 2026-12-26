/*
 * dsched_rp2350_riscv.c — what the RP2350 half of the scheduler port needs of the Hazard3 core: its interrupt
 * controller (Xh3irq, datasheet 3.8.6.1), its machine-mode PMP switch (3.8.6.2) and its event hint (3.8.6.3).
 */
#include <stdint.h>

#include "dsched_riscv.h"
#include "dsched_rp2350.h"
#include "rp2350_sio.h"

#define MEIEA      "0xbe0"
#define MEIFA      "0xbe2"
#define MEIPRA     "0xbe3"
#define MEINEXT    "0xbe4"
#define MEICONTEXT "0xbe5"
#define PMPCFGM0   "0xbd0"

/* Wired to nothing (3.8.6.1.2), and above the port's interrupts, so that among equals it comes last. */
#define IRQ_SWITCH 46u
#define IRQ_COUNT  52u

typedef void (*dsched_vector_t)(void);

static dsched_vector_t *g_table;

/* The arrays are seen 16 bits at a time: the index in the low bits, the window in the high half. */
static inline uint32_t window(unsigned irq)
{
    return (1u << (16u + irq % 16u)) | (irq / 16u);
}

void dsched_arch_irq_enable(unsigned irq)
{
    __asm__ volatile("csrc " MEIPRA ", %0" : : "r"((0xFu << (16u + 4u * (irq % 4u))) | (irq / 4u)));
    __asm__ volatile("csrs " MEIEA ", %0" : : "r"(window(irq)));
}

void dsched_arch_send_event(void)
{
    __asm__ volatile("slt x0, x0, x1");
}

void dsched_rp2350_install_vectors(dsched_vector_t *table)
{
    g_table = table;
    table[RP2350_IRQ_SIO_BELL] = dsched_rp2350_bell_irq;
    table[RP2350_IRQ_SIO_MTIMECMP] = dsched_rp2350_timer_irq;
}

void dsched_riscv_irq_init(void)
{
    for (uint32_t i = 0; i <= IRQ_COUNT / 16u; i++) {
        __asm__ volatile("csrw " MEIEA ", %0" : : "r"(i));
        __asm__ volatile("csrw " MEIFA ", %0" : : "r"(i));
    }
    __asm__ volatile("csrw " MEICONTEXT ", zero");
    dsched_arch_irq_enable(IRQ_SWITCH);
    __asm__ volatile("csrw mie, %0" : : "r"(1u << 11));
}

void dsched_riscv_pend_switch(void)
{
    __asm__ volatile("csrs " MEIFA ", %0" : : "r"(window(IRQ_SWITCH)) : "memory");
}

bool dsched_riscv_dispatch(void)
{
    bool wanted = false;
    for (;;) {
        uint32_t next;
        /* Reading a forced interrupt here also clears it. */
        __asm__ volatile("csrr %0, " MEINEXT : "=r"(next) : : "memory");
        if ((int32_t)next < 0) {
            return wanted;
        }
        unsigned irq = (next >> 2) & 0x1FFu;
        if (irq == IRQ_SWITCH) {
            wanted = true;
        } else {
            g_table[irq]();
        }
    }
}

/* Both regions NAPOT and read-only. This core orders the permission bits R, W, X (erratum RP2350-E6). */
void dsched_riscv_guard_on(void)
{
    __asm__ volatile("csrw pmpcfg0, %0" : : "r"(0x1C1Cu));
    __asm__ volatile("csrw " PMPCFGM0 ", 3");
}
