/* What the conformance and stack-fault images (tests/qemu/m33/conformance) need of the machine: `virt`. */
#include "semihost.h"
#include "virt.h"

void qemu_libc_init(void);

#define qemu_clock_init() ((void)0)
#define qemu_irqs_on()    rv_irqs_on()
