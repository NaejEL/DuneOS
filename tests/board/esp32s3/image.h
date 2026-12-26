/* image.h — what the test images of the ESP32-S3 share: console, watchdog, reports, the way back to DuneOS. */
#ifndef DUNEOS_S3_IMAGE_H
#define DUNEOS_S3_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Given by each image. image_main() runs on core 0 with interrupts masked, image_core1_main() on core 1 once
 * image_start_core1() was called; the port is set up on both. Neither returns. */
extern const char image_name[];
void image_main(void) __attribute__((noreturn));
void image_core1_main(void) __attribute__((noreturn));
void image_start_core1(void);

/* Text to a log in RAM. Any core, any context; never waits. The formats are bare_fmt.h's. */
void image_print(const char *s);
void image_printf(const char *fmt, ...);

/* Core 0, often: sends the log to the PC, serves the commands, feeds the watchdog while both cores beat. */
void image_poll(void);
void image_beat(unsigned core);

/* What the image is doing, for a report. */
void image_doing(const char *what);
/* The verdict is printed: from here on the board goes back to DuneOS when the PC says nothing for two minutes. */
void image_finished(void);

/* A microsecond clock the tests do not move (the timer's second counter). */
uint64_t image_wall_us(void);
/* The registers the port's rules depend on, for this core. */
void image_describe(void);

#endif
