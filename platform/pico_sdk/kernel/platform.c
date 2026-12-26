/* The RP2350's answers to duneos/platform.h and duneos/sys_backend.h. */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bare.h"
#include "bare_internal.h"
#include "bare_report.h"
#include "boot_record.h"
#include "kernel_platform.h"
#include "rp2350_hal.h"

#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/platform.h"
#include "duneos/sys_backend.h"

static const char *TAG = "platform";
static void (*s_panic_put)(char c);

/* The kept fault goes to the log ring, which outlives resets as well, so it can be read whenever a PC connects. */
static void log_kept_fault(void)
{
    bare_report_t r;
    if (!bare_report_take(&r)) return;
    if (r.kind == BARE_REPORT_PANIC) {
        klog_e(TAG, "previous run: %s", r.note);
        return;
    }
    klog_e(TAG, "previous run: exception %lu on core %lu, task %s", (unsigned long)r.exc, (unsigned long)r.core, r.task);
    klog_e(TAG, "  pc 0x%08lx lr 0x%08lx sp 0x%08lx r0 0x%08lx r1 0x%08lx", (unsigned long)r.r[6],
           (unsigned long)r.r[5], (unsigned long)r.r[8], (unsigned long)r.r[0], (unsigned long)r.r[1]);
    klog_e(TAG, "  cfsr 0x%08lx hfsr 0x%08lx mmfar 0x%08lx bfar 0x%08lx", (unsigned long)r.cfsr,
           (unsigned long)r.hfsr, (unsigned long)r.mmfar, (unsigned long)r.bfar);
}

void duneos_platform_early_console(void)
{
    log_kept_fault();
}

duneos_reset_cause_t duneos_platform_reset_cause(void)
{
    switch (boot_record_cause()) {
    case BOOT_AFTER_FAULT: return DUNEOS_RESET_PANIC;
    case BOOT_AFTER_HANG:  return DUNEOS_RESET_TASK_WDT;
    default:               return DUNEOS_RESET_OTHER;
    }
}

uint32_t duneos_platform_boot_stack_bytes(void)
{
    return KERNEL_BOOT_STACK;
}

const duneos_vfs_backend_t *duneos_platform_console_backend(void)
{
    return NULL;
}

int duneos_platform_jtag_take(void *buf, size_t n)
{
    (void)buf;
    (void)n;
    return 0;
}

void duneos_sys_restart(void)
{
    if (!osal_in_isr() && osal_task_current()) usb_console_settle(20);
    boot_record_expect_reset();
    bare_reboot_to_reporter();
}

void platform_reboot_to_drive(void)
{
    usb_console_settle(100);
    bare_reboot_to_drive();
}

/* get_sys_info(CHIP_INFO): four words, the last two the chip's 64-bit id (datasheet 5.4.8.17). */
#define SYS_INFO_CHIP_INFO 0x0001u

void platform_chip_id(uint8_t *id, size_t n)
{
    int (*get_sys_info)(uint32_t *, uint32_t, uint32_t) = rp2350_rom_lookup('G' | 'S' << 8, RP2350_ROM_FUNC_FLAG);
    uint32_t words[9] = { 0 };
    if (get_sys_info) get_sys_info(words, sizeof(words) / sizeof(words[0]), SYS_INFO_CHIP_INFO);
    const uint8_t *bytes = (const uint8_t *)words;
    for (size_t i = 0; i < n; i++) id[i] = bytes[8u + 7u - i];
}

uint32_t duneos_sys_free_heap(void)
{
    osal_mem_info_t info;
    osal_mem_info(OSAL_MEM_ANY, &info);
    return (uint32_t)info.total_free;
}

bool duneos_sys_restarted(void)
{
    return boot_record_cause() == BOOT_AFTER_REBOOT;
}

void duneos_sys_capture_panic_output(void (*put)(char c))
{
    s_panic_put = put;
}

/* PicoLibc's vsnprintf takes no lock and no heap for the integer and string formats these lines use. */
void osal_dsched_panic_print(const char *fmt, ...)
{
    char line[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    for (const char *p = line; *p && s_panic_put; p++) s_panic_put(*p);
}

void duneos_sys_console_error(const char *tag, const char *line)
{
    char out[256];
    int n = snprintf(out, sizeof(out), "E %s: %s", tag, line);
    if (n > (int)sizeof(out) - 1) n = (int)sizeof(out) - 1;
    if (n > 0) usb_console_log(out, (size_t)n);
}

/* The bare layer's own pre-reset flush. */
void bare_console_flush(unsigned ms)
{
    (void)ms;
}

/* A panic of the scheduler, an assertion or abort(): the text is kept for the next boot. */
static void __attribute__((noreturn)) die(const char *text)
{
    bare_report_t r = { .kind = BARE_REPORT_PANIC };
    snprintf(r.note, sizeof(r.note), "%s", text);
    osal_dsched_panic_print("[KERN] panic: %s\n", text);
    bare_report_store(&r);
    bare_reboot_to_reporter();
}

void dsched_arm_report(const char *why)
{
    die(why);
}

void panic(const char *fmt, ...)
{
    die(fmt ? fmt : "panic");
}

void abort(void)
{
    die("abort");
}

void __assert_func(const char *file, int line, const char *func, const char *expr)
{
    (void)file;
    char text[40];
    snprintf(text, sizeof(text), "assert %s:%d %s", func ? func : "?", line, expr ? expr : "");
    die(text);
}
