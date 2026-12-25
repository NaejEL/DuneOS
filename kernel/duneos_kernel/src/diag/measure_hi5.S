/*
 * MEASURE-01: the interrupt-off sampler. A level-5 timer interrupt (CCOMPARE2, interrupt 16) on
 * each core, above everything the kernel masks (a critical section raises PS.INTLEVEL to 3), so
 * it fires on time while a section runs. It stores, once per period, two words in a ring in
 * DRAM and re-arms itself:
 *
 *   word 0: CCOUNT with its low 5 bits replaced by the PS bits of the interrupted code
 *   word 1: the interrupted PC
 *
 * and nothing else: the analysis runs in a task (measure.c). The handler touches no flash and no
 * stack: it saves a2-a5 in the per-core context, which measure.c lays out as measure_hi5_ctx_t
 * (offsets below). a0 is free here: the level-5 vector saved it in EXCSAVE5.
 *
 * It also adds the cycles between its first and last instruction to CTX_BUSY (32-bit, wrapping:
 * the drain task folds it into a 64-bit total at least every few seconds), so the report can say
 * how much of the core the instrument's own interrupt took. The vector's entry and the rfi are
 * not in it.
 *
 * Measurement builds only (CONFIG_DUNEOS_DIAG_MEASURE, Xtensa). It replaces the weak default
 * xt_highint5 of ESP-IDF; ESP32-S3 and ESP32 leave level 5 free unless the interrupt watchdog
 * is set to it (CONFIG_ESP_SYSTEM_CHECK_INT_LEVEL_5).
 */
#include "sdkconfig.h"

#if defined(CONFIG_DUNEOS_DIAG_MEASURE) && defined(__XTENSA__)

#define CTX_SAVE_A2   0
#define CTX_SAVE_A3   4
#define CTX_SAVE_A4   8
#define CTX_SAVE_A5   12
#define CTX_HEAD      16
#define CTX_RING      20
#define CTX_MASK      24
#define CTX_PERIOD    28
#define CTX_T_IN      32
#define CTX_BUSY      36

    .section .iram1, "ax"
    .global     xt_highint5
    .type       xt_highint5, @function
    .align      4
xt_highint5:
    rsr         a0, prid
    extui       a0, a0, 13, 1
    bnez        a0, .Lmeasure_core1
    movi        a0, measure_hi5_ctx0
    j           .Lmeasure_have_ctx
.Lmeasure_core1:
    movi        a0, measure_hi5_ctx1
.Lmeasure_have_ctx:
    s32i        a2, a0, CTX_SAVE_A2
    s32i        a3, a0, CTX_SAVE_A3
    s32i        a4, a0, CTX_SAVE_A4
    s32i        a5, a0, CTX_SAVE_A5
    mov         a5, a0                      /* a5 = this core's context */

    rsr         a2, ccount
    s32i        a2, a5, CTX_T_IN
    rsr         a3, epc5
    rsr         a4, eps5
    extui       a4, a4, 0, 5                /* PS bits: INTLEVEL and EXCM */
    movi        a0, -32
    and         a0, a0, a2
    or          a4, a4, a0                  /* a4 = word 0 */

    l32i        a0, a5, CTX_PERIOD
    add         a0, a0, a2
    wsr         a0, ccompare2               /* re-arm, and clear this interrupt */
    esync

    l32i        a0, a5, CTX_HEAD
    l32i        a2, a5, CTX_MASK
    and         a2, a2, a0                  /* slot = head & mask */
    addi        a0, a0, 1
    s32i        a0, a5, CTX_HEAD
    l32i        a0, a5, CTX_RING
    addx8       a2, a2, a0                  /* &ring[slot] (8 bytes each) */
    s32i        a4, a2, 0
    s32i        a3, a2, 4

    rsr         a3, ccount
    l32i        a4, a5, CTX_T_IN
    sub         a3, a3, a4
    l32i        a4, a5, CTX_BUSY
    add         a4, a4, a3
    s32i        a4, a5, CTX_BUSY

    l32i        a2, a5, CTX_SAVE_A2
    l32i        a3, a5, CTX_SAVE_A3
    l32i        a4, a5, CTX_SAVE_A4
    l32i        a5, a5, CTX_SAVE_A5
    rsr         a0, excsave5
    rfi         5

    .size       xt_highint5, . - xt_highint5

#endif
