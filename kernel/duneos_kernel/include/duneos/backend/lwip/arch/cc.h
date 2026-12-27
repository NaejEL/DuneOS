#pragma once

/* What lwIP asks of a compiler and a platform (its doc, "Porting"). */

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int sys_prot_t;

/* htons() and the like are the C library's. */
#define LWIP_DONT_PROVIDE_BYTEORDER_FUNCTIONS

uint32_t duneos_lwip_random(void);
#define LWIP_RAND() duneos_lwip_random()

#define LWIP_PLATFORM_DIAG(x) do { } while (0)

#ifdef NDEBUG
#define LWIP_NOASSERT 1
#endif
#define LWIP_PLATFORM_ASSERT(message) assert(0 && message)
/* A wrong argument is the caller's error, returned to it: not a fault of the kernel. */
#define LWIP_ERROR(message, expression, handler) do { if (!(expression)) { handler; } } while (0)

#ifdef __cplusplus
}
#endif
