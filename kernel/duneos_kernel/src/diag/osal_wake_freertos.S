/* osal_wake_freertos.S — the conformance image on FreeRTOS: the cycle count as an interrupt is entered (osal_wake.c),
 * in front of ESP-IDF's _frxt_int_enter(), which saves a12 and a13 at the same two places. */
#include "xtensa_context.h"

    .section .iram1.osal_wake, "ax"
    .literal_position
    .align  4
    .global __wrap__frxt_int_enter
__wrap__frxt_int_enter:
    s32i    a12, a1, XT_STK_A12
    s32i    a13, a1, XT_STK_A13
    rsr.prid a12
    extui   a12, a12, 13, 1
    movi    a13, osal_wake_entered
    addx4   a13, a12, a13
    rsr.ccount a12
    s32i    a12, a13, 0
    l32i    a12, a1, XT_STK_A12
    l32i    a13, a1, XT_STK_A13
    j       __real__frxt_int_enter
