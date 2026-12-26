/*
 * What keeps an image honest while it runs: the watchdog and the heartbeat of each core, the fault record a reboot
 * keeps, and the two ways out (the reporter, the ROM's USB drive). Shared by the bare images and the kernel.
 */
#include <stdarg.h>

#include "bare_cpu.h"
#include "bare.h"
#include "bare_fmt.h"
#include "bare_internal.h"
#include "bare_log.h"
#include "rp2350_hal.h"

#include "hardware/watchdog.h"
#ifdef __riscv
#include "hardware/structs/psm.h"
#endif

#define WATCHDOG_MS 3000u
#define FEED_PERIOD_MS 100u

extern void Reset_Handler(void);

__attribute__((weak)) const char *bare_image_name(void)
{
    return "bare";
}

void bare_copy_text(char *dst, unsigned cap, const char *src)
{
    unsigned i = 0;
    for (; i + 1 < cap && src[i]; i++)
        dst[i] = src[i];
    for (; i < cap; i++)
        dst[i] = 0;
}

static bare_task_name_fn name_hook;
static volatile uint32_t beats[2];
static volatile uint32_t registered_mask = 1u;
static uint32_t last_seen[2];
static uint32_t last_feed_ms;

void bare_set_task_name_hook(bare_task_name_fn fn)
{
    name_hook = fn;
}

const char *bare_task_name(void)
{
    const char *n = name_hook ? name_hook() : 0;
    return n ? n : "-";
}

void bare_core_register(unsigned core)
{
    if (core < 2) {
        beats[core]++;
        __atomic_fetch_or(&registered_mask, 1u << core, __ATOMIC_ACQ_REL);
    }
}

void bare_core_beat(unsigned core)
{
    if (core < 2)
        beats[core]++;
}

uint32_t bare_uptime_ms(void)
{
    return (uint32_t)(rp2350_time_us() / 1000u);
}

void bare_print(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    bare_log_write(s, n);
}

void bare_printf(const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    size_t n = bare_vformat(buf, sizeof buf, fmt, ap);
    va_end(ap);
    bare_log_write(buf, n < sizeof buf ? n : sizeof buf - 1);
}

/* A watchdog reset must come back on the same cores: like the boot ROM's own reboot, it leaves the processors' cold
 * reset, the first stage of the power-on sequence, alone. Nothing to do on Arm, the default. */
static inline void keep_architecture(void)
{
#ifdef __riscv
    hw_clear_bits(&psm_hw->wdsel, PSM_WDSEL_PROC_COLD_BITS);
#endif
}

/* An image in flash starts again the ordinary way, through the boot ROM, which sets the flash up. */
#ifdef DUNEOS_IMAGE_IN_FLASH
#define REBOOT_PC 0u
#define REBOOT_SP 0u
#else
#define REBOOT_PC ((uint32_t)(uintptr_t)Reset_Handler)
#define REBOOT_SP ((uint32_t)(uintptr_t)&__stack_top_core0)
#endif

/* §5.2.4: the watchdog boot vector. The reboot lands in Reset_Handler with the stack reset, so a
 * hang or a fault on either core ends in the reporter, never in the boot path that would start
 * whatever program is in flash. The pico-sdk's watchdog code sets the scratch registers
 * (SCRATCH4-7) and what the watchdog resets (PSM WDSEL, E19: never leave other blocks off). */
void bare_watchdog_arm(void)
{
    watchdog_reboot(REBOOT_PC, REBOOT_SP, WATCHDOG_MS);
    keep_architecture();
}

void bare_watchdog_service(void)
{
    uint32_t now = bare_uptime_ms();
    if (now - last_feed_ms < FEED_PERIOD_MS)
        return;
    last_feed_ms = now;
    uint32_t mask = __atomic_load_n(&registered_mask, __ATOMIC_ACQUIRE);
    uint32_t fresh = 0;
    for (unsigned c = 0; c < 2; c++) {
        uint32_t b = beats[c];
        if (b != last_seen[c])
            fresh |= 1u << c;
        last_seen[c] = b;
    }
    bare_kept_state_t st = { .beat = { beats[0], beats[1] }, .registered = mask,
                             .feed_ok = fresh, .uptime_ms = now };
    bare_copy_text(st.image, sizeof st.image, bare_image_name());
    bare_kept_state_store(&st);
    if ((fresh & mask) == mask)
        watchdog_update();
}

void bare_reboot_to_reporter(void)
{
    cpu_irqs_off();
    watchdog_reboot(REBOOT_PC, REBOOT_SP, 1);
    keep_architecture();
    for (;;)
        cpu_nop();
}

void bare_reboot_to_drive(void)
{
    bare_console_flush(150);
    cpu_irqs_off();
#ifdef __riscv
    /* The ROM refuses its reboot call to RISC-V code it entered through the watchdog vector, so this writes what that
     * call would (§5.2.4.1): the magic entry point, BOOTSEL as the stack pointer, and two zero parameters. */
    watchdog_hw->scratch[2] = 0;
    watchdog_hw->scratch[3] = 0;
    watchdog_reboot(0xb007c0d3u, RP2350_REBOOT_BOOTSEL, 1);
    keep_architecture();
#else
    rp2350_rom_reboot(RP2350_REBOOT_BOOTSEL | RP2350_REBOOT_NO_RETURN, 1, 0, 0);
#endif
    for (;;)
        cpu_nop();
}

static inline __attribute__((noreturn)) void keep_fault(bare_report_t *r)
{
    const char *name = bare_task_name();
    for (unsigned i = 0; i + 1 < sizeof r->task && name[i]; i++)
        r->task[i] = name[i];
    bare_report_store(r);
    bare_reboot_to_reporter();
}

#ifdef __riscv
/* The record's fields in this architecture: r[] is a0 to a4, ra, mepc, mstatus, sp, and exc is mcause. */
void rv_on_fault(const rv_fault_t *f)
{
    bare_report_t r = { .kind = BARE_REPORT_CPU_FAULT, .core = f->hart, .exc = f->mcause,
                        .r = { f->x[10], f->x[11], f->x[12], f->x[13], f->x[14], f->x[1], f->mepc, f->mstatus,
                               f->x[2] } };
    keep_fault(&r);
}

static const char *exc_name(uint32_t e)
{
    switch (e) {
    case 1: return "FetchFault";
    case 2: return "IllegalInstruction";
    case 3: return "Breakpoint";
    case 4: return "LoadAlignment";
    case 5: return "LoadFault";
    case 6: return "StoreAlignment";
    case 7: return "StoreFault";
    case 8:
    case 11: return "Ecall";
    default: return "interrupt";
    }
}

static void print_registers(const bare_report_t *r)
{
    bare_printf("a0 %08x a1 %08x a2 %08x a3 %08x\r\n", r->r[0], r->r[1], r->r[2], r->r[3]);
    bare_printf("a4 %08x ra %08x pc %08x mstatus %08x\r\n", r->r[4], r->r[5], r->r[6], r->r[7]);
    bare_printf("sp %08x\r\n", r->r[8]);
}
#else
void arm_on_fault(const arm_fault_t *f)
{
    bare_report_t r = { .kind = BARE_REPORT_CPU_FAULT, .core = f->core, .exc = f->exc,
                        .cfsr = f->cfsr, .hfsr = f->hfsr, .mmfar = f->mmfar, .bfar = f->bfar };
    for (unsigned i = 0; i < 9; i++)
        r.r[i] = f->r[i];
    keep_fault(&r);
}

static const char *exc_name(uint32_t e)
{
    switch (e) {
    case 2: return "NMI";
    case 3: return "HardFault";
    case 4: return "MemManage";
    case 5: return "BusFault";
    case 6: return "UsageFault";
    case 7: return "SecureFault";
    default: return "interrupt";
    }
}

static void print_registers(const bare_report_t *r)
{
    bare_printf("r0 %08x r1 %08x r2 %08x r3 %08x\r\n", r->r[0], r->r[1], r->r[2], r->r[3]);
    bare_printf("r12 %08x lr %08x pc %08x xpsr %08x\r\n", r->r[4], r->r[5], r->r[6], r->r[7]);
    bare_printf("frame at %08x\r\n", r->r[8]);
    bare_printf("CFSR %08x HFSR %08x MMFAR %08x BFAR %08x\r\n", r->cfsr, r->hfsr, r->mmfar, r->bfar);
}
#endif

void bare_report_print(const bare_report_t *r)
{
    bare_printf("\r\n=== FAULT REPORT ===\r\n");
    if (r->kind == BARE_REPORT_PANIC) {
        bare_printf("panic on the way: %s\r\n", r->note);
        return;
    }
    bare_printf("core %u, %s (exception %u), task %s\r\n", r->core, exc_name(r->exc), r->exc, r->task);
    print_registers(r);
}
