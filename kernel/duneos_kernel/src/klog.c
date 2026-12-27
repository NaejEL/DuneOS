/*
 * Kernel ring-buffer logger.
 *
 * Messages are formatted as "[L]<ms>[tag] message\n" (<ms> since boot) and written into
 * a circular buffer (memory a warm reset keeps on the ESP32, ESP32-S3 and ESP32-P4, DRAM elsewhere). The buffer is
 * exposed through /dev/kmsg so that a shell can dump it with
 * `dmesg` without polluting app stdout.
 *
 * In non-silent builds each message is also forwarded to ESP_LOGx so the
 * USB/UART console shows live output during development.
 *
 * Ring semantics: write always succeeds (overwrites oldest data on wrap).
 * Readers track their own absolute position; if they fall too far behind
 * they start from the oldest available byte.
 *
 * Thread / ISR safety: an OSAL spinlock guards the ring so klog_write can
 * be called from any task context without initialization ceremony.
 */

#include "duneos/hal_time.h"
#include "duneos/klog.h"
#include "duneos/klog_ring.h"

#include "duneos/sys_backend.h"
#include "duneos/osal.h"

#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stddef.h>

#if defined(CONFIG_DUNEOS_KLOG_RING_RTC) && defined(DUNEOS_NOINIT_LARGE)
#define KLOG_RING_CAP  16384
#define KLOG_RING_ATTR DUNEOS_NOINIT
#elif defined(CONFIG_DUNEOS_KLOG_RING_RTC)
/* RTC SLOW is 8 KiB shared with the liveness and TWDT records; 7680 B plus the
 * header leaves 276 B of rtc_slow_seg free on the m5stack-core link map. */
#define KLOG_RING_CAP  7680
#define KLOG_RING_ATTR DUNEOS_NOINIT
#else
#define KLOG_RING_CAP  16384
#define KLOG_RING_ATTR
#endif

static KLOG_RING_ATTR struct {
    klog_ring_hdr_t hdr;
    char            data[KLOG_RING_CAP];
} s_klog_store;

static const klog_ring_t s_ring = {
    .hdr      = &s_klog_store.hdr,
    .data     = s_klog_store.data,
    .capacity = KLOG_RING_CAP,
};

static bool            s_ring_checked = false;
static osal_spinlock_t s_mux          = OSAL_SPINLOCK_INIT;

static void (*s_listener)(void);

/* ----- ring helpers ------------------------------------------------------ */

/* The first access of a boot validates the header, whichever API makes it. A warm ring
 * keeps the previous boot's lines, which /sys/fs/pstore shows; a cold one (power-on
 * garbage, another capacity or version) starts empty. */
static void ring_ensure(void)
{
    if (s_ring_checked) return;
    klog_ring_attach(&s_ring);
    s_ring_checked = true;
}

/* ----- ROM-printf capture ------------------------------------------------- */

/* ROM-channel output (_esp_error_check_failed file:line, abort details,
 * panic dumps) goes to the ROM console — UART0, physically absent on the
 * CardPuter — so every intercepted-abort diagnosis was flying blind.
 * Route the ROM channel into the ring: readable post-mortem via `dmesg`
 * whenever the system survives (app-kill recovery), and, with the ring in RTC
 * memory, after the panic reboot too. Lock-free on purpose:
 * this runs in exception context where taking s_mux could deadlock; a torn
 * byte in a panic message beats a hung panic handler. */
static void rom_putc(char c)
{
    ring_ensure();
    klog_ring_put(&s_ring, c);
}

void klog_capture_rom_output(void)
{
    ring_ensure();
    duneos_sys_capture_panic_output(rom_putc);
}

void klog_put_raw(char c)
{
    rom_putc(c);
}

/* ----- public API -------------------------------------------------------- */

/* Lines, in two pieces that nothing comes between; the second without its newline. */
static void ring_add(const char *a, size_t na, const char *b, size_t nb)
{
    osal_critical_enter(&s_mux);
    ring_ensure();
    klog_ring_append(&s_ring, a, na);
    klog_ring_append(&s_ring, b, nb);
    if (nb) klog_ring_put(&s_ring, '\n');
    osal_critical_exit(&s_mux);
    if (s_listener && !osal_in_isr()) s_listener();
}

void klog_foreign(char level, const char *tag, const char *text)
{
    char head[64];
    int n = snprintf(head, sizeof(head), "[%c]%llu[%.32s] ", level,
                     (unsigned long long)(duneos_hal_monotonic_us() / 1000u), tag);
    size_t len = strcspn(text, "\n");
    ring_add(head, (size_t)n, text, len);
}

bool klog_launches;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    char line[256];
    int prefix_len = snprintf(line, sizeof(line), "[%c]%llu[%s] ", level,
                              (unsigned long long)(duneos_hal_monotonic_us() / 1000u), tag);
    if (prefix_len < 0) prefix_len = 0;
    if (prefix_len >= (int)sizeof(line)) prefix_len = (int)sizeof(line) - 1;

    va_list ap;
    va_start(ap, fmt);
    int msg_len = vsnprintf(line + prefix_len,
                            sizeof(line) - (size_t)prefix_len,
                            fmt, ap);
    va_end(ap);
    if (msg_len < 0) msg_len = 0;

    size_t total = (size_t)prefix_len + (size_t)msg_len;
    if (total >= sizeof(line)) total = sizeof(line) - 1;
    if (total == 0 || line[total - 1] != '\n') {
        if (total < sizeof(line) - 1) line[total++] = '\n';
    }
    line[total] = '\0';

    /* Keep DEBUG out of the persistent ring: the loader emits one line per
     * relocation section (~180 per app load), which otherwise floods the
     * ring and evicts the boot sequence before it can be read back.
     * DEBUG still reaches the live console below when explicitly enabled. */
    if (level != 'D') ring_add(line, total, "", 0);

    /* Forward only errors to ESP_LOG — I/W stay in the ring buffer only. */
    if (level == 'E') duneos_sys_console_error(tag, line + prefix_len);
}

/* ----- ring read API (used by /dev/kmsg in drv_klog.c) -------------------- */

size_t klog_ring_write_pos(void)
{
    ring_ensure();
    return klog_ring_pos_write(&s_ring);
}

size_t klog_ring_oldest(void)
{
    ring_ensure();
    size_t oldest = klog_ring_pos_oldest(&s_ring);
    size_t boot   = s_klog_store.hdr.boot_abs;
    return oldest > boot ? oldest : boot;
}

bool klog_ring_at_line_start(size_t pos)
{
    return klog_ring_is_line_start(&s_ring, pos);
}

size_t klog_ring_read(size_t *abs_pos, char *buf, size_t max_len)
{
    if (!abs_pos || !buf || max_len == 0) return 0;

    osal_critical_enter(&s_mux);
    ring_ensure();
    size_t n = klog_ring_copy(&s_ring, abs_pos, buf, max_len);
    osal_critical_exit(&s_mux);
    return n;
}

uint64_t klog_line_ms(size_t pos)
{
    return klog_ring_line_ms(&s_ring, pos, klog_ring_oldest());
}

/* No lock on the previous boot's lines: nothing writes them, and one this boot overwrites
 * meanwhile is only text cut short. */
bool klog_prev_boot(void)
{
    size_t start, end;
    ring_ensure();
    return klog_ring_prev(&s_ring, &start, &end);
}

size_t klog_prev_boot_piece(uint32_t *at, char *buf, size_t n)
{
    ring_ensure();
    return klog_ring_prev_piece(&s_ring, at, buf, n);
}

void klog_set_listener(void (*fn)(void))
{
    s_listener = fn;
}
