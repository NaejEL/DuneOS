/* The ESP32-S3 half of the scheduler port, as the start code of an image uses it. */
#ifndef DUNEOS_DSCHED_ESP32S3_H
#define DUNEOS_DSCHED_ESP32S3_H

#include <stdint.h>

/* Core 0, once, before any core: starts the common clock and the two alarms, and names their handlers. */
void dsched_esp32s3_clock_init(void);
/* Each core, after dsched_xtensa_core_init(): cuts every other interrupt source from this core, then connects its
 * alarm and its directed interrupt. */
void dsched_esp32s3_core_irqs(void);
/* Core 0: resets core 1, which the ROM then sends to `entry` with no usable stack. */
void dsched_esp32s3_start_core1(void (*entry)(void));

#endif
