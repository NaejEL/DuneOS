/* TLSF without its messages and assertions, which would bring stdio into the kernel. */
#include <stdio.h>

#define printf(...)     ((void)0)
#define tlsf_assert(x)  ((void)0)

#include "tlsf.c"
