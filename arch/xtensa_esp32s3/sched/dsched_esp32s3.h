/* The ESP32-S3 half of the scheduler port, as the start code of an image uses it. */
#ifndef DUNEOS_DSCHED_ESP32S3_H
#define DUNEOS_DSCHED_ESP32S3_H

#include <stdint.h>

#ifdef DSCHED_XTENSA_CHAIN
/* In an ESP-IDF image, whose code owns the clock, the interrupt lines and the second core: the handler of this core's
 * alarm, and what it calls ten times a second. */
void dsched_esp32s3_timer_irq(void);
/* Each core, with that handler in place: its alarm, which was FreeRTOS's tick, on the clock of esp_timer. */
void dsched_esp32s3_alarm_start(void);
void dsched_esp32s3_pulse(void);

/* For a check image: the time between two pulses from the next one on; 0 gives the usual one back. */
void dsched_esp32s3_pulse_every(uint32_t us);

/* The most an alarm was served after its time since the last call, in microseconds: a pulse serves one that was lost. */
uint32_t dsched_esp32s3_alarm_late(unsigned core);

/* The alarm of a core, for a fault report, in microseconds from now: when its next pulse is due, what the scheduler
 * asked for, the target the code wrote and the one the comparator holds. `raised`: its interrupt is pending.
 * `late_us`: the most a pulse was ever late. */
typedef struct {
    int32_t  pulse_in, deadline_in, written_in, loaded_in;
    uint32_t raised, late_us;
} dsched_esp32s3_alarm_t;

void dsched_esp32s3_alarm(unsigned core, dsched_esp32s3_alarm_t *out);
/* The registers the alarms share, for the same report: configuration, interrupts enabled, interrupts raised, and the
 * counter each of the two comparators follows. */
void dsched_esp32s3_alarm_regs(uint32_t out[5]);
#endif

/* Core 0, once, before any core: starts the common clock and the two alarms, and names their handlers. */
void dsched_esp32s3_clock_init(void);
/* Each core, after dsched_xtensa_core_init(): cuts every other interrupt source from this core, then connects its
 * alarm and its directed interrupt. */
void dsched_esp32s3_core_irqs(void);
/* Core 0: resets core 1, which the ROM then sends to `entry` with no usable stack. */
void dsched_esp32s3_start_core1(void (*entry)(void));

#endif
