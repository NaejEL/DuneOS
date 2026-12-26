/* Between the files of the QEMU `virt` images. */
#ifndef QEMU_RISCV_VIRT_H
#define QEMU_RISCV_VIRT_H

#include "rv_cpu.h"

/* Provided by the image, run by each core on its interrupt stack with interrupts masked. */
void qemu_main(unsigned core) __attribute__((noreturn));

void qemu_core_setup(unsigned core);
void qemu_start_core1(void);
void qemu_stack_report(void);

#endif
