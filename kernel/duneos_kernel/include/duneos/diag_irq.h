#pragma once
/* An interrupt raised by software on the calling core, for a measuring build: `fn` runs in its handler. False from
 * a chip that has none. */
#include <stdbool.h>

bool duneos_diag_irq_start(void (*fn)(void *), void *arg);
void duneos_diag_irq_raise(void);
void duneos_diag_irq_stop(void);

/* The owner of the interrupt lines answers "not supported" to a handler in C at level 3. */
bool duneos_diag_irq_level3_refused(void);
