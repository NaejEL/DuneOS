#pragma once
/* What lwip_sys_arch.c takes from lwIP: its integer types, two options and the assertion. */
#include <stdint.h>
#include <stdlib.h>

typedef uint8_t  u8_t;
typedef uint32_t u32_t;
typedef int      sys_prot_t;

#ifndef LWIP_TCPIP_CORE_LOCKING
#define LWIP_TCPIP_CORE_LOCKING 0
#endif
#define LWIP_PLATFORM_ASSERT(message)      abort()
#define LWIP_ASSERT(message, assertion)    do { if (!(assertion)) abort(); } while (0)
