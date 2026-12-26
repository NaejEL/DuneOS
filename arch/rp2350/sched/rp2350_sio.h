/*
 * rp2350_sio.h — the SIO registers the scheduler port uses, with the datasheet section of each (RP2350 datasheet, 2026
 * text, Chapter 3 "Processor subsystem"). The Secure SIO is at 0xd0000000; the images run in Secure state.
 */
#ifndef DUNEOS_RP2350_SIO_H
#define DUNEOS_RP2350_SIO_H

#include <stdint.h>

#define RP2350_SIO_BASE 0xD0000000u
/* The host test of the chip half replaces the accessor with a model of the registers (tests/host/sched/rp2350_chip). */
#ifndef RP2350_SIO
#define RP2350_SIO(off) (*(volatile uint32_t *)(uintptr_t)(RP2350_SIO_BASE + (off)))
#endif

/* What the caller wrote before a doorbell ring is visible to the other core before its interrupt can arrive. The host
 * test replaces it with a counter. */
#ifndef RP2350_SIO_FENCE
#define RP2350_SIO_FENCE() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#endif

#define SIO_CPUID          0x000u   /* 3.1.2 */
#define SIO_FIFO_ST        0x050u   /* 3.1.5: bit0 VLD, bit1 RDY, bit2 WOF, bit3 ROE (write clears) */
#define SIO_FIFO_WR        0x054u
#define SIO_FIFO_RD        0x058u
#define SIO_FIFO_VLD       (1u << 0)
#define SIO_FIFO_RDY       (1u << 1)

/* 3.1.6 Doorbells: eight flags per direction, one interrupt per core (SIO_IRQ_BELL, 26). Level: raised until every flag
 * is clear. RP2350-E2 (appendix D): a write at 0x180..0x1fc also releases the SIO spinlock 128 bytes below, so locks
 * 0 to 4, 8 to 9 (as 0x1xx writes are used) and 12 to 15 must stay unused; the port uses no SIO spinlock. */
#define SIO_DOORBELL_OUT_SET 0x180u
#define SIO_DOORBELL_IN_SET  0x188u
#define SIO_DOORBELL_IN_CLR  0x18Cu

/* 3.1.8 (RISC-V timer, usable by Arm): one 64-bit counter shared by both cores, a 64-bit compare register per core.
 * The interrupt (SIO_IRQ_MTIMECMP, 29) is level: asserted while MTIME >= MTIMECMP, unsigned, 64 bits. MTIME_CTRL
 * EN (bit 0) counts the system-level tick; the tick generator of the bare image gives 1 microsecond. */
#define SIO_MTIME_CTRL     0x1A4u
#define SIO_MTIME          0x1B0u
#define SIO_MTIMEH         0x1B4u
#define SIO_MTIMECMP       0x1B8u
#define SIO_MTIMECMPH      0x1BCu
#define SIO_MTIME_CTRL_EN  (1u << 0)

#define RP2350_IRQ_SIO_BELL     26u
#define RP2350_IRQ_SIO_MTIMECMP 29u

#endif
