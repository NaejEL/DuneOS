#pragma once

#include <stdint.h>

#ifdef TEST_IIO
/* The CardPuter's port and battery, and a channel of a second unit on a port of its own. */
#define DUNEOS_SHARED_COUNT 2
#define DUNEOS_SHARED_LIST \
    { "grove", "uart1,i2c-0", 0, 2, (const int8_t[]){ 2, 1 } }, \
    { "aux",   "aux0",        0, 1, (const int8_t[]){ 14 } }
#define DUNEOS_BATTERY_TYPE_ADC_SIMPLE 1
#define DUNEOS_IIO_DEV_LIST(X) X(0, 1) X(1, 2)
#define DUNEOS_IIO_CHANNEL_LIST(X) X(0, 1, 0, 0) X(0, 1, 1, 0) X(0, 1, 9, -1) X(1, 2, 3, 1)
#define DUNEOS_IIO_SHARED_LIST(X) X(0, 1, 2) X(1, 14)
#endif
