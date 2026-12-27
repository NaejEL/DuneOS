#pragma once
/* An interrupt raised by software on the calling core, for a measuring build: `fn` runs in its handler. */
#include <stdbool.h>

bool duneos_diag_irq_start(void (*fn)(void *), void *arg);
void duneos_diag_irq_raise(void);
void duneos_diag_irq_stop(void);
