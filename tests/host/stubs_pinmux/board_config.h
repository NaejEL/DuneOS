#pragma once

#include <stdint.h>

/* Two groups: "grove" idles pulled up, "aux" idles floating. */
#define DUNEOS_SHARED_COUNT 2
#define DUNEOS_SHARED_LIST \
    { "grove", "uart1,i2c-0", 1, 2, (const int8_t[]){ 2, 1 } }, \
    { "aux",   "aux0",        0, 1, (const int8_t[]){ 7 } }
