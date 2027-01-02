/*
 * fault_record.c — what each core was doing when a watchdog or a panic stopped the chip, kept across the reset and
 * written to the log by the next start. ESP-IDF's own text goes to a console that a board with USB OTG does not have.
 */
#include "fault_record.h"

#include <string.h>

#include "duneos/klog.h"
#include "dsched_esp32s3.h"
#include "dsched_xtensa.h"
#include "rtos_internal.h"

#include "esp_attr.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "esp_private/panic_reason.h"
#include "xtensa_context.h"

#define MAGIC 0xD5C4ED01u
#define DEPTH 6u

typedef struct {
    uint32_t magic;
    char     why[32];
    uint32_t lock[3];
    uint32_t alarms[5];
    struct {
        uint32_t pc[DEPTH];
        uint32_t ps;
        uint32_t held;
        dsched_esp32s3_alarm_t alarm;
        char     task[12];
    } core[portNUM_PROCESSORS];
} record_t;

static RTC_NOINIT_ATTR record_t s_record;

extern void *g_exc_frames[];
void dsched_port_lock_state(uint32_t out[3]);
void __real_esp_panic_handler(panic_info_t *info);

static void trace(unsigned c, const XtExcFrame *f)
{
    esp_backtrace_frame_t b = { .pc = (uint32_t)f->pc, .sp = (uint32_t)f->a1, .next_pc = (uint32_t)f->a0 };
    s_record.core[c].ps = (uint32_t)f->ps;
    for (unsigned i = 0; i < DEPTH; i++) {
        s_record.core[c].pc[i] = esp_cpu_process_stack_pc(b.pc);
        if (b.next_pc == 0u || !esp_backtrace_get_next_frame(&b)) {
            break;
        }
    }
}

/* --- What ESP-IDF's panic prints ---------------------------------------------------------------- *
 * Its own versions ask FreeRTOS for the name of the task. The record has it. */

void __wrap_panic_print_registers(const void *frame, int core)
{
    static const char *const names[] = { "PC", "PS", "A0", "A1", "A2", "A3", "A4", "A5", "A6", "A7", "A8", "A9",
                                         "A10", "A11", "A12", "A13", "A14", "A15", "SAR", "EXCCAUSE", "EXCVADDR",
                                         "LBEG", "LEND", "LCOUNT" };
    const uint32_t *r = (const uint32_t *)frame + 1;
    const dsched_task_t *t = dsched_g.core[core].cur;
    panic_print_str("Core ");
    panic_print_dec(core);
    panic_print_str(", task ");
    panic_print_str(t != NULL && t->name != NULL ? t->name : "?");
    for (unsigned n = 0; n < sizeof names / sizeof names[0]; n++) {
        panic_print_str(n % 4u == 0u ? "\r\n" : "  ");
        panic_print_str(names[n]);
        panic_print_str(": 0x");
        panic_print_hex((int)r[n]);
    }
}

void __wrap_panic_soc_fill_info(void *frame, panic_info_t *info)
{
    static const char *const reasons[] = { "Unknown reason", "Debug exception, or the end of a stack",
                                           "Double exception", "Unhandled kernel exception", "Coprocessor exception",
                                           "Interrupt wdt timeout on CPU0", "Interrupt wdt timeout on CPU1",
                                           "Cache error" };
    const uint32_t cause = (uint32_t)((const XtExcFrame *)frame)->exccause;
    info->reason = reasons[cause < sizeof reasons / sizeof reasons[0] ? cause : 0u];
    info->description = NULL;
    if (cause == PANIC_RSN_INTWDT_CPU0 || cause == PANIC_RSN_INTWDT_CPU1) {
        info->core = cause == PANIC_RSN_INTWDT_CPU0 ? 0 : 1;
        info->exception = PANIC_EXCEPTION_IWDT;
    } else if (cause == PANIC_RSN_DEBUGEXCEPTION) {
        info->exception = PANIC_EXCEPTION_DEBUG;
    }
}

/* The other core stands still by now. */
void __wrap_esp_panic_handler(panic_info_t *info)
{
    memset(&s_record, 0, sizeof s_record);
    const char *why = info->reason != NULL ? info->reason : "";
    strlcpy(s_record.why, why, sizeof s_record.why);
    dsched_port_lock_state(s_record.lock);
    dsched_esp32s3_alarm_regs(s_record.alarms);
    for (unsigned c = 0; c < portNUM_PROCESSORS; c++) {
        dsched_esp32s3_alarm(c, &s_record.core[c].alarm);
        s_record.core[c].held = dsched_xtensa_holds(c);
        const dsched_task_t *t = dsched_g.core[c].cur;
        strlcpy(s_record.core[c].task, t != NULL && t->name != NULL ? t->name : "?", sizeof s_record.core[c].task);
        if (g_exc_frames[c] != NULL) {
            trace(c, g_exc_frames[c]);
        }
    }
    s_record.magic = MAGIC;
    __real_esp_panic_handler(info);
}

void fault_record_report(void)
{
    if (s_record.magic != MAGIC) {
        return;
    }
    s_record.magic = 0u;
    s_record.why[sizeof s_record.why - 1u] = '\0';
    klog_w("sched", "last fault: %s; lock next %u serving %u owner %u", s_record.why, (unsigned)s_record.lock[0],
           (unsigned)s_record.lock[1], (unsigned)s_record.lock[2]);
    const uint32_t *r = s_record.alarms;
    klog_w("sched", "alarms: conf %08x enabled %x raised %x, targets %08x %08x", (unsigned)r[0], (unsigned)r[1],
           (unsigned)r[2], (unsigned)r[3], (unsigned)r[4]);
    for (unsigned c = 0; c < portNUM_PROCESSORS; c++) {
        const dsched_esp32s3_alarm_t *a = &s_record.core[c].alarm;
        const uint32_t *pc = s_record.core[c].pc;
        s_record.core[c].task[sizeof s_record.core[c].task - 1u] = '\0';
        klog_w("sched", "core %u: task '%s' PS %08x held %u, at %08x %08x %08x %08x %08x %08x", c, s_record.core[c].task,
               (unsigned)s_record.core[c].ps, (unsigned)s_record.core[c].held, (unsigned)pc[0], (unsigned)pc[1],
               (unsigned)pc[2], (unsigned)pc[3], (unsigned)pc[4], (unsigned)pc[5]);
        /* Microseconds from the moment of the fault; the alarm in the chip's own ticks. */
        klog_w("sched", "core %u: pulse due in %d, asked for %d, target written %d loaded %d, raised %u,"
               " worst delay %u",
               c,
               (int)a->pulse_in, (int)a->deadline_in, (int)a->written_in, (int)a->loaded_in, (unsigned)a->raised, (unsigned)a->late_us);
    }
}
