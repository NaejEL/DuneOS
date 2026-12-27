#pragma once
#ifdef __linux__
#include <endian.h>
#else
#include_next <machine/endian.h>
#endif
