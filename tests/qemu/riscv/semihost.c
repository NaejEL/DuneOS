/* Semihosting calls of the QEMU test images: print a string, end the run with a status. */
#include <stdint.h>

#include "semihost.h"

uint32_t sh_call(uint32_t op, const void *arg);

void sh_puts(const char *s)
{
    (void)sh_call(0x04u, s);
}

void sh_exit(int rc)
{
    static uint32_t block[2];
    block[0] = 0x20026u;
    block[1] = (uint32_t)rc;
    (void)sh_call(0x20u, block);
    for (;;) {
    }
}
