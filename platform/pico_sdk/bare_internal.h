#pragma once
/* Between the files of the bare image; nothing here is for the code that runs on it. */
#include <stdint.h>

#include "bare_report.h"

typedef enum { BARE_CLOCK_SYS, BARE_CLOCK_XOSC } bare_clock_t;

void bare_clocks_init(void);
uint32_t bare_clock_measure_khz(bare_clock_t which);
uint32_t bare_clock_peri_hz(void);
uint32_t bare_clock_sys_hz(void);

void bare_usb_init(void);
void bare_console_init(void);
void bare_console_poll(void);
void bare_console_flush(unsigned ms);

void bare_watchdog_arm(void);
void bare_watchdog_service(void);
uint32_t bare_uptime_ms(void);

void bare_copy_text(char *dst, unsigned cap, const char *src);
void bare_reboot_to_reporter(void) __attribute__((noreturn));
void bare_report_print(const bare_report_t *r);

/* Faults to order: provided by the architecture (arm_inject.c, rv_inject.c). kind: 0 bad address,
 * 1 illegal instruction, 2 endless loop with interrupts masked, 3 an interrupt that recurses until its stack's limit. */
void bare_arch_inject_fault(int kind);
int bare_arch_irqstack_limited(void);

/* How many commands the console served, for the reporter's wait (bare_start.c). */
unsigned bare_console_command_count(void);
