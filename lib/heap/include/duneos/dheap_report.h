#pragma once

#include "duneos/dheap.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Says on the panic channel what was refused and who called. The platform's. */
void dheap_refused(const char *what, const void *p, dheap_error_t why);

#ifdef __cplusplus
}
#endif
