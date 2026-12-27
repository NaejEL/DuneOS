#pragma once
#include <stdbool.h>
#include <stddef.h>
extern int model_faults;
bool model_clocks_off(void);
/* Whether a register of either engine still holds these bytes. */
bool model_holds(const void *secret, size_t len);
