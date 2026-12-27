/* The USB Serial/JTAG port as bytes, for the terminal of a shell (ADR 087). */

#include "duneos/hal_usj.h"
#include "duneos/platform.h"

int duneos_platform_jtag_take(void *buf, size_t n)
{
    return duneos_hal_usj_take(buf, n);
}
