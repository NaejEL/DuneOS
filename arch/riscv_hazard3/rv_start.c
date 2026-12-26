#include "rv_cpu.h"

_Static_assert(sizeof(rv_fault_t) == 144u, "the record of rv_vectors.S");

extern uint32_t __data_start;
extern uint32_t __data_end;
extern const uint32_t __data_load;
extern uint32_t __bss_start;
extern uint32_t __bss_end;

extern void (*__init_array_start[])(void);
extern void (*__init_array_end[])(void);

void bare_start(void) __attribute__((noreturn));
void rv_start(void) __attribute__((noreturn));

void rv_start(void)
{
    const uint32_t *src = &__data_load;
    for (uint32_t *dst = &__data_start; dst < &__data_end;)
        *dst++ = *src++;
    for (uint32_t *dst = &__bss_start; dst < &__bss_end;)
        *dst++ = 0;
    for (void (**ctor)(void) = __init_array_start; ctor < __init_array_end; ctor++)
        (*ctor)();
    bare_start();
}
