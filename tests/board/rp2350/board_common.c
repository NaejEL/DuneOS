/*
 * board_common.c — the start-up print and the panic path the three images of a board session share (SPEC-SCHED-02).
 */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "bare.h"
#include "board_common.h"
#include "bare_fmt.h"
#ifdef __riscv
#include "dsched_riscv.h"
#define dsched_arch_describe dsched_riscv_describe
#define dsched_arch_report   dsched_riscv_report
#else
#include "dsched_armv8m.h"
#define dsched_arch_describe dsched_arm_describe
#define dsched_arch_report   dsched_arm_report
#endif
#include "dsched_rp2350.h"
#include "duneos/dsched_port.h"

void panic(const char *fmt, ...);

static void line(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(buf, sizeof buf, fmt, ap);
    va_end(ap);
    bare_print(buf);
}

void board_describe(unsigned core)
{
    if (core == 0u) {
        bare_printf("image %s, built %s %s\r\n", bare_image_name(), __DATE__, __TIME__);
        bare_printf("scheduler lock at %p\r\n", dsched_rp2350_lock_address());
    }
    dsched_arch_describe(core, line);
}

/* The port's panic ends here: the text goes to the record the watchdog reboot keeps, which the next boot prints; the
 * RAM log is cleared at that boot, so a panic text only written there would never reach the PC. */
void dsched_arch_report(const char *why)
{
    char buf[40];
    unsigned n = 0;
    const char *tag = "core ";
    while (*tag != 0 && n + 1u < sizeof buf)
        buf[n++] = *tag++;
    buf[n++] = (char)('0' + (unsigned)dsched_port_core_id());
    buf[n++] = ':';
    buf[n++] = ' ';
    while (*why != 0 && n + 1u < sizeof buf)
        buf[n++] = *why++;
    buf[n] = 0;
    panic(buf);
}
