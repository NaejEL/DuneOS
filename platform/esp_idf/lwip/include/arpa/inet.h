#pragma once
#include "lwip/sockets.h"

/* The two names Mbed TLS calls; the rest of the socket names stay the kernel's own. */
#define inet_ntop(family, src, dst, size) lwip_inet_ntop(family, src, dst, size)
#define inet_pton(family, src, dst)       lwip_inet_pton(family, src, dst)
