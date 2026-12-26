/* Semihosting calls of the QEMU test images: print a string, end the run with a status. */
#include <stdint.h>

#include "semihost.h"

static uint32_t call(uint32_t op, const void *arg)
{
    register uint32_t r0 __asm__("r0") = op;
    register const void *r1 __asm__("r1") = arg;
    __asm__ volatile("bkpt 0xab" : "+r"(r0) : "r"(r1) : "memory");
    return r0;
}

void sh_puts(const char *s)
{
    (void)call(0x04u, s);
}

void sh_exit(int rc)
{
    static uint32_t block[2];
    block[0] = 0x20026u;
    block[1] = (uint32_t)rc;
    (void)call(0x20u, block);
    for (;;) {
    }
}
