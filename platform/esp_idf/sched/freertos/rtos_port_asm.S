/*
 * rtos_port_asm.S — the four hooks of ESP-IDF's vectors (xtensa_rtos.h). They serve the interrupts that come before a
 * core has a scheduler: the handler runs on the stack it cut into and returns there. From dsched_start() on, the
 * vectors of arch/xtensa_lx7/sched take the interrupts of level 1 and these are no longer reached.
 */
#include "xtensa_rtos.h"

    .section .iram1, "ax"

    .global _frxt_int_enter
    .type   _frxt_int_enter, @function
    .align  4
_frxt_int_enter:
    s32i    a12, a1, XT_STK_A12
    s32i    a13, a1, XT_STK_A13
    mov     a12, a0
    call0   _xt_context_save
    mov     a0, a12
    ret

    .global _frxt_int_exit
    .type   _frxt_int_exit, @function
    .align  4
_frxt_int_exit:
    rsil    a0, XCHAL_EXCM_LEVEL
    call0   _xt_context_restore
    l32i    a0, a1, XT_STK_EXIT
    ret

/* No thread owns a coprocessor here: ESP-IDF's handler then reports an invalid use. */
    .global _frxt_task_coproc_state
    .type   _frxt_task_coproc_state, @function
    .align  4
_frxt_task_coproc_state:
    movi    a15, 0
    ret

    .global _frxt_coproc_exc_hook
    .type   _frxt_coproc_exc_hook, @function
    .align  4
_frxt_coproc_exc_hook:
    ret
