#include "arm_cpu.h"

extern uint32_t __data_start;
extern uint32_t __data_end;
extern const uint32_t __data_load;
extern uint32_t __bss_start;
extern uint32_t __bss_end;

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

void bare_start(void) __attribute__((noreturn));

/* Entered from the boot ROM (a RAM image, or the flash stage) and again, with the stack reset,
 * when the watchdog reboots into the reporter. `.data` is copied from its pristine copy kept
 * inside the image, so both entries start from the same state. */
void Reset_Handler(void)
{
    arm_cpsid();
    arm_core_init(__vectors_core0);
    const uint32_t *src = &__data_load;
    for (uint32_t *dst = &__data_start; dst < &__data_end;)
        *dst++ = *src++;
    for (uint32_t *dst = &__bss_start; dst < &__bss_end;)
        *dst++ = 0;
    for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++)
        (*ctor)();
    bare_start();
}
