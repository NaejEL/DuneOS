#pragma once
/* What the bare image of the RP2350 gives the code that runs on it (the scheduler port and its
 * test suites). Everything here is callable from core 0 unless a line says otherwise. */
#include <stddef.h>
#include <stdint.h>

/* Called once on core 0, after the clocks and the 1 us tick generators run (TIMER0 counts
 * microseconds), with interrupts masked. The default (bare_app.c) blinks the backlight and
 * serves the commands; code that replaces it defines its own bare_main(). Never returns. */
void bare_main(void) __attribute__((noreturn));

/* Text to the log kept in RAM, which USB serial and UART0 drain. Any core, any context, an
 * interrupt included; the call never waits. The format is bare_fmt.h's (%c %s %d %u %x %p,
 * 0 and a width, l or ll). */
void bare_print(const char *s);
void bare_printf(const char *fmt, ...);

/* One pass of the USB device stack and of the console drain. Core 0, task context only: it
 * is how the image talks while interrupts stay masked, so a caller with a loop calls it often. */
void bare_usb_poll(void);

/* Goes to the USB drive (§5.4.8.24 reboot, BOOTSEL), after the log has been given a moment to
 * leave. Any core. Never returns. */
void bare_reboot_to_drive(void) __attribute__((noreturn));

/* The name of the task running on this core, for a fault report; the default is "-". */
typedef const char *(*bare_task_name_fn)(void);
void bare_set_task_name_hook(bare_task_name_fn fn);
const char *bare_task_name(void);

/* The watchdog resets the chip when a registered core stops calling bare_core_beat(), however
 * busy the other one is. Core 0 is registered from the start; the code that starts core 1
 * registers it, from either core, before core 1 runs. */
void bare_core_register(unsigned core);
void bare_core_beat(unsigned core);

/* The name of the image, for the kept records; the default is "bare". An image that wants its runs told apart
 * defines this. */
const char *bare_image_name(void);

/* A test session keeps in RAM that survives a reset what it is doing: the test that started last and, once the run
 * ends, its totals. The next boot prints them first, so a reset in the middle of a test is named and a PC that connects
 * late still gets the totals. Any core. */
void bare_run_begin(void);
void bare_run_test(const char *name);
void bare_run_end(uint32_t run, uint32_t failed);
const char *bare_run_test_name(void);

/* What a person in front of the board sees (SPEC-SCHED-02 board session): on a board that declares a WS2812B
 * (`leds:` in board.yaml) a steady colour at the board's low brightness cap, blue while running, green when the
 * run passed, red when it failed; on a board with only a backlight, steady while running, one blink a second
 * when passed, five a second when failed (bare_status_poll() makes the blinks, from any loop that runs at the
 * end). Any core, never inside a suite: setting it costs a few register writes. BARE_STATE_OFF is for a heartbeat. */
typedef enum { BARE_STATE_OFF, BARE_STATE_RUNNING, BARE_STATE_PASSED, BARE_STATE_FAILED } bare_state_t;
void bare_status_set(bare_state_t state);
void bare_status_poll(void);
