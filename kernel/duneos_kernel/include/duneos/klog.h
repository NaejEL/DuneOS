#pragma once

/*
 * Kernel-internal logging API.
 *
 * All kernel subsystems use klog_* instead of ESP_LOGx so that:
 *   1. Messages are captured in the in-RAM ring buffer, readable via /dev/kmsg
 *   2. The UART is kept clean for the shell (no interleaved log spam)
 *   3. Production builds can silence the kernel entirely with DUNEOS_KERNEL_SILENT
 *
 * Only errors (klog_e) are forwarded to ESP_LOGx — I/W/D stay in the ring
 * buffer only, readable via /dev/kmsg (the `dmesg` command in the shell).
 *
 * To silence: add CONFIG_DUNEOS_KERNEL_SILENT=y to sdkconfig.defaults.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef CONFIG_DUNEOS_KERNEL_SILENT

#define klog_i(tag, fmt, ...)  do {} while (0)
#define klog_w(tag, fmt, ...)  do {} while (0)
#define klog_e(tag, fmt, ...)  do {} while (0)
#define klog_d(tag, fmt, ...)  do {} while (0)

#else

void klog_write(char level, const char *tag, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));

#define klog_i(tag, fmt, ...)  klog_write('I', tag, fmt, ##__VA_ARGS__)
#define klog_w(tag, fmt, ...)  klog_write('W', tag, fmt, ##__VA_ARGS__)
#define klog_e(tag, fmt, ...)  klog_write('E', tag, fmt, ##__VA_ARGS__)
#define klog_d(tag, fmt, ...)  klog_write('D', tag, fmt, ##__VA_ARGS__)

#endif /* CONFIG_DUNEOS_KERNEL_SILENT */

/* What each app start logs about itself: its manifest, where its code went, what its memory cost.
 * About 500 B for one command, so off by default: the log ring also holds the end of the boot before,
 * which these lines would push out in a few commands. On and off at run time:
 * /sys/module/supervisor/parameters/log_launches. */
extern bool klog_launches;
#define klog_launch(tag, fmt, ...)                             \
    do {                                                       \
        if (klog_launches) klog_i(tag, fmt, ##__VA_ARGS__);    \
    } while (0)

/*
 * Ring buffer access — used internally by drv_klog.c to serve /dev/kmsg.
 * Not part of the kernel ABI exposed to apps.
 *
 * klog_ring_read: copy up to max_len bytes starting at *abs_pos into buf.
 *   Updates *abs_pos to the position after the last byte read.
 *   Returns number of bytes copied (0 = no new data / caught up).
 *
 * klog_ring_write_pos: current absolute write head (exclusive end of valid data).
 * klog_ring_oldest:    oldest absolute position of this boot still in the ring.
 */
size_t klog_ring_read(size_t *abs_pos, char *buf, size_t max_len);
size_t klog_ring_write_pos(void);
size_t klog_ring_oldest(void);

/*
 * klog_ring_at_line_start: false for a position inside a line, or at the oldest byte of a
 *   ring that has wrapped, which may be one.
 *
 * klog_line_ms: when the line starting at `pos` was written, in ms since boot. A ROM panic
 *   line carries no time and takes that of the line before it.
 *
 * klog_prev_boot, klog_prev_boot_piece: the lines the boot before this one left in the ring,
 *   as console text (klog_ring.h), for /sys/fs/pstore/console-ramoops-0.
 *
 * klog_set_listener: `fn` runs, in the writer's task and outside the ring lock, after
 *   each line enters the ring; /dev/kmsg uses it to wake a blocked reader.
 */
bool     klog_ring_at_line_start(size_t pos);
uint64_t klog_line_ms(size_t pos);
bool     klog_prev_boot(void);
size_t   klog_prev_boot_piece(uint32_t *at, char *buf, size_t n);
void klog_set_listener(void (*fn)(void));

/* A warning or an error of the SDK's own code, already on the console: into the ring alone. */
void klog_foreign(char level, const char *tag, const char *text);

/* One character of a text the kernel did not write (the SDK's start-up). No lock. */
void klog_put_raw(char c);

/* Route esp_rom_printf (panic/assert/abort output, normally lost on boards
 * with no UART0 header) into the klog ring. Call once at kernel init. */
void klog_capture_rom_output(void);

/*
 * /dev/kmsg write, with Linux /dev/kmsg semantics (ADR 019): one write() is one
 * record. A leading "<N>" (syslog level 0..7) picks the level, default info; the
 * record is one line, truncated to KLOG_REC_TEXT_MAX. Pure, in klog_ring.c.
 *
 * klog_record_parse: strips the prefix, drops trailing newlines, turns every other
 *   control character into a space (a record can never forge a second line) and
 *   cuts at outsz-1 and KLOG_REC_TEXT_MAX. Returns the text length (out is NUL
 *   terminated), 0 for an empty record. *level is 'E', 'W', 'I' or 'D'.
 *
 * klog_rate_admit: one writer's budget, KLOG_RATE_MAX records per KLOG_RATE_WINDOW_MS.
 *   A refused record is counted; the first admitted record after a refusal gets the
 *   count in *dropped (0 otherwise), so a flood is reported once.
 */
#define KLOG_REC_TEXT_MAX    160
#define KLOG_RATE_MAX        20u
#define KLOG_RATE_WINDOW_MS  1000u

typedef struct {
    uint32_t window_start_ms;
    uint32_t used;
    uint32_t dropped;
    bool     started;
} klog_rate_t;

size_t klog_record_parse(const char *buf, size_t len, char *level, char *out, size_t outsz);
bool   klog_rate_admit(klog_rate_t *r, uint32_t now_ms, uint32_t *dropped);
