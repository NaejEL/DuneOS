#include "console_log.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>

/* A klog line is at most 255 B. The line sits in static memory: a stack buffer of
 * that size on every ESP_LOG call eats the boot task's margin (LEG-37). A second
 * writer that finds it taken (another task, or a log inside a write) formats a short
 * line on its own stack rather than wait for a preempted holder. */
#define LOG_LINE  256
#define LOG_BRIEF 48

static const console_log_ops_t *s_ops;
static int                      s_handle = -1;
static char                     s_line[LOG_LINE];
static atomic_flag              s_busy = ATOMIC_FLAG_INIT;

int console_log_open(const console_log_ops_t *ops)
{
    int h = ops->open("/dev/console", O_WRONLY);
    if (h < 0) return h;
    s_ops    = ops;
    s_handle = h;
    return 0;
}

bool console_log_active(void)
{
    return s_handle >= 0;
}

static int emit(char *line, size_t cap, const char *fmt, va_list ap)
{
    int n = vsnprintf(line, cap, fmt, ap);
    if (n <= 0 || s_handle < 0) return n;
    size_t len = (size_t)n;
    if (len >= cap) {
        len = cap - 1;
        line[len - 1] = '\n';
    }
    (void)s_ops->write(s_handle, line, len);
    return n;
}

int console_log_vprintf(const char *fmt, va_list ap)
{
    if (!atomic_flag_test_and_set(&s_busy)) {
        int n = emit(s_line, sizeof(s_line), fmt, ap);
        atomic_flag_clear(&s_busy);
        return n;
    }
    char brief[LOG_BRIEF];
    return emit(brief, sizeof(brief), fmt, ap);
}
