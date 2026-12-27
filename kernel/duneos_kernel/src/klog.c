/*
 * Kernel ring-buffer logger.
 *
 * Messages are formatted as "[L][tag] message\n" and written into a circular
 * buffer (memory a warm reset keeps on the ESP32, ESP32-S3 and ESP32-P4, DRAM elsewhere). The buffer is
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
 * header leaves 284 B of rtc_slow_seg free on the m5stack-core link map. */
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

/* When each recent line was written, for /dev/kmsg's timestamp field: the low 16 bits of the
 * line's ring position (a ring is far smaller than 64 KiB, so they name a line uniquely) and
 * its time in ms (1 ms resolution: a 32-bit microsecond stamp would wrap in 72 minutes, and the field is that time times 1000; ADR 019). A circular table of the last KLOG_STAMPS writes, 384 B. */
static uint16_t s_stamp_pos[KLOG_STAMPS];
static uint32_t s_stamp_ms[KLOG_STAMPS];
static uint8_t  s_stamp_next;
static uint8_t  s_stamp_used;

static void (*s_listener)(void);

/* ----- ring helpers ------------------------------------------------------ */

/* The first access of a boot validates the header, whichever API makes it. A
 * warm ring keeps the previous boot's lines; a cold one (power-on garbage,
 * another capacity or version) starts empty. */
static void ring_ensure(void)
{
    if (s_ring_checked) return;
    if (klog_ring_attach(&s_ring)) {
        static const char sep[] =
            "[I][klog] --- ring kept from previous boot ---\n";
        klog_ring_append(&s_ring, sep, sizeof(sep) - 1);
    }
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

/* One line, in two pieces, `rest` to its newline or its end. */
static void ring_line(const char *head, const char *rest)
{
    uint32_t now_ms = (uint32_t)(duneos_hal_monotonic_us() / 1000u);
    osal_critical_enter(&s_mux);
    ring_ensure();
    s_stamp_pos[s_stamp_next] = (uint16_t)klog_ring_pos_write(&s_ring);
    s_stamp_ms[s_stamp_next]  = now_ms;
    s_stamp_next              = (uint8_t)((s_stamp_next + 1u) % KLOG_STAMPS);
    if (s_stamp_used < KLOG_STAMPS) s_stamp_used++;
    klog_ring_append(&s_ring, head, strlen(head));
    klog_ring_append(&s_ring, rest, strcspn(rest, "\n"));
    klog_ring_put(&s_ring, '\n');
    osal_critical_exit(&s_mux);
    if (s_listener && !osal_in_isr()) s_listener();
}

void klog_foreign(char level, const char *tag, const char *text)
{
    char head[40];
    (void)snprintf(head, sizeof(head), "[%c][%.32s] ", level, tag);
    ring_line(head, text);
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    char line[256];
    int prefix_len = snprintf(line, sizeof(line), "[%c][%s] ", level, tag);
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
    if (level != 'D') ring_line("", line);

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
    return klog_ring_pos_oldest(&s_ring);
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

bool klog_line_time_us(size_t pos, uint64_t *us)
{
    uint64_t now_ms = duneos_hal_monotonic_us() / 1000u;
    bool     found  = false;

    osal_critical_enter(&s_mux);
    for (unsigned i = 0; i < s_stamp_used && !found; i++) {
        if (s_stamp_pos[i] != (uint16_t)pos) continue;
        uint64_t ms = (now_ms & ~0xFFFFFFFFULL) | s_stamp_ms[i];
        if (ms > now_ms) ms -= 1ULL << 32;
        *us   = ms * 1000u;
        found = true;
    }
    osal_critical_exit(&s_mux);
    return found;
}

void klog_set_listener(void (*fn)(void))
{
    s_listener = fn;
}
