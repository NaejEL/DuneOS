/*
 * image.c — the ground under the ESP32-S3 test images: a program loaded in SRAM by the boot ROM, with no FreeRTOS and
 * no flash.
 *
 * The console is the chip's USB serial/JTAG block, polled. The way back needs no hand: the PC resets that block's chip
 * into download mode by the serial control lines, whatever the cores do; and every end the image knows goes through the
 * RTC watchdog, whose reset reads the strapping pins again and boots DuneOS from flash. Never the core reset: after a
 * reset into download mode by USB it would land in the ROM again.
 */
#include <stdarg.h>
#include <stdatomic.h>

#include "soc/extmem_reg.h"
#include "soc/gpio_reg.h"
#include "soc/interrupt_core0_reg.h"
#include "soc/interrupt_core1_reg.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/system_reg.h"
#include "soc/systimer_reg.h"
#include "soc/timer_group_reg.h"
#include "soc/usb_serial_jtag_reg.h"

#include "bare_fmt.h"
#include "dsched_esp32s3.h"
#include "dsched_xtensa.h"
#include "duneos/dsched_port.h"
#include "image.h"

#define R(addr) (*(volatile uint32_t *)(uintptr_t)(addr))

#define IRQ_STACK    4096u
#define FATAL_STACK  2048u
#define LOG_BYTES    24576u
#define LINE_FATAL   24u            /* a level-4 line: above everything that calls the scheduler */

#define REPORT_US    20000000u      /* after a report: longer than the watchdog needs to reset the chip */
#define NO_PC_US     10000000u      /* no USB frame seen for this long: there is no PC, or no USB */
#define IDLE_US      120000000u     /* nothing received after the verdict */
#define FEED_US      100000u

/* RTC watchdog, in ticks of its 136 kHz oscillator. Stage 0 counts double. */
#define RWDT_KEY       0x50D83AA1u
#define RWDT_HZ        136000u
#define RWDT_ACT_IRQ   1u
#define RWDT_ACT_CHIP  4u

extern uint32_t image_bss[], image_bss_end[];
extern void (*image_ctors[])(void);
extern void (*image_ctors_end[])(void);
extern void image_entry1(void);

uint8_t image_stack0[IRQ_STACK] __attribute__((aligned(64), section(".noinit")));
uint8_t image_stack1[IRQ_STACK] __attribute__((aligned(64), section(".noinit")));
__asm__(".global image_stack0_top\nimage_stack0_top = image_stack0 + 4096\n"
        ".global image_stack1_top\nimage_stack1_top = image_stack1 + 4096\n");
static uint8_t g_fatal_stack[2][FATAL_STACK] __attribute__((aligned(16)));

static char g_log[LOG_BYTES];
static uint32_t g_log_len;
static uint32_t g_log_sent;
static _Atomic uint32_t g_log_lock;

static volatile uint32_t g_beats[2];
static volatile uint32_t g_cores = 1u;
static const char *volatile g_doing = "start";
static uint64_t g_last_sof, g_last_rx, g_last_feed;
static volatile bool g_finished;

/* --- Trace ------------------------------------------------------------------------------------------------------ */

/* How far an image went, in the end of the RTC memory, which DuneOS leaves alone: the next image prints it. */
typedef struct {
    uint32_t magic;
    uint32_t step;
    uint32_t cause;             /* of the reset before that image */
    uint32_t fault_pc, fault_cause;
    char     image[12];
    char     doing[32];
} trace_t;

#define TRACE       ((volatile trace_t *)(uintptr_t)0x50001F00u)
#define TRACE_MAGIC 0x53334454u

static const char *const g_steps[] = { "entry", "watchdogs", "clock", "80 MHz", "USB", "running", "finished", "report",
                                       "reset asked", "core reset" };

static void trace_step(uint32_t step)
{
    TRACE->step = step;
}

static void trace_text(volatile char *to, uint32_t cap, const char *s)
{
    uint32_t i = 0u;
    for (; i + 1u < cap && s[i] != 0; i++) {
        to[i] = s[i];
    }
    to[i] = 0;
}

/* --- Clock and resets ------------------------------------------------------------------------------------------- */

uint64_t image_wall_us(void)
{
    R(SYSTIMER_UNIT1_OP_REG) = SYSTIMER_TIMER_UNIT1_UPDATE;
    while ((R(SYSTIMER_UNIT1_OP_REG) & SYSTIMER_TIMER_UNIT1_VALUE_VALID) == 0u) {
    }
    uint32_t lo = R(SYSTIMER_UNIT1_VALUE_LO_REG);
    for (;;) {
        uint32_t hi = R(SYSTIMER_UNIT1_VALUE_HI_REG);
        uint32_t again = R(SYSTIMER_UNIT1_VALUE_LO_REG);
        if (again == lo) {
            return (((uint64_t)hi << 32) | lo) >> 4;
        }
        lo = again;
    }
}

static void wait_us(uint32_t us)
{
    uint64_t end = image_wall_us() + us;
    while (image_wall_us() < end) {
    }
}

static void rwdt_set(uint32_t act0, uint32_t ticks0, uint32_t act1, uint32_t ticks1)
{
    R(RTC_CNTL_WDTWPROTECT_REG) = RWDT_KEY;
    R(RTC_CNTL_WDTCONFIG0_REG) = 0u;
    R(RTC_CNTL_WDTCONFIG1_REG) = ticks0 / 2u;
    R(RTC_CNTL_WDTCONFIG2_REG) = ticks1;
    R(RTC_CNTL_WDTFEED_REG) = RTC_CNTL_WDT_FEED;
    R(RTC_CNTL_WDTCONFIG0_REG) = RTC_CNTL_WDT_EN | (act0 << RTC_CNTL_WDT_STG0_S) | (act1 << RTC_CNTL_WDT_STG1_S) |
                                 (7u << RTC_CNTL_WDT_CPU_RESET_LENGTH_S) | (7u << RTC_CNTL_WDT_SYS_RESET_LENGTH_S) |
                                 RTC_CNTL_WDT_CHIP_RESET_EN | (20u << RTC_CNTL_WDT_CHIP_RESET_WIDTH_S);
    R(RTC_CNTL_WDTWPROTECT_REG) = 0u;
}

static void rwdt_feed(void)
{
    R(RTC_CNTL_WDTWPROTECT_REG) = RWDT_KEY;
    R(RTC_CNTL_WDTFEED_REG) = RTC_CNTL_WDT_FEED;
    R(RTC_CNTL_WDTWPROTECT_REG) = 0u;
}

/* All four watchdogs. Timer group 0 and the RTC one have a flash-boot mode, on from reset, that runs whenever the
 * strapping pins say flash: it starts as soon as the forced download mode is cleared. */
static void watchdogs_off(void)
{
    for (unsigned i = 0; i < 2u; i++) {
        R(TIMG_WDTWPROTECT_REG(i)) = RWDT_KEY;
        R(TIMG_WDTCONFIG0_REG(i)) = 0u;
        R(TIMG_WDTFEED_REG(i)) = 1u;
        R(TIMG_WDTWPROTECT_REG(i)) = 0u;
    }
    R(RTC_CNTL_WDTWPROTECT_REG) = RWDT_KEY;
    R(RTC_CNTL_WDTCONFIG0_REG) = 0u;
    R(RTC_CNTL_WDTWPROTECT_REG) = 0u;
}

/* A hang is an interrupt after 3 s, then a reset of the whole chip 10 s later whatever the report does. */
static void rwdt_arm(void)
{
    R(RTC_CNTL_SWD_WPROTECT_REG) = RTC_CNTL_SWD_WKEY_VALUE;
    R(RTC_CNTL_SWD_CONF_REG) |= RTC_CNTL_SWD_AUTO_FEED_EN;
    R(RTC_CNTL_SWD_WPROTECT_REG) = 0u;
    R(RTC_CNTL_INT_ENA_REG) = RTC_CNTL_WDT_INT_ENA;
    R(RTC_CNTL_INT_CLR_REG) = RTC_CNTL_WDT_INT_CLR;
    rwdt_set(RWDT_ACT_IRQ, 3u * RWDT_HZ, RWDT_ACT_CHIP, 10u * RWDT_HZ);
}

/* The last resort: it may come back in the ROM's loader, but never leaves the board dead. */
static __attribute__((noreturn)) void reset_core(void)
{
    trace_step(9u);
    R(RTC_CNTL_OPTIONS0_REG) |= RTC_CNTL_SW_SYS_RST;
    for (;;) {
    }
}

static void console_forget_pc(void);

static __attribute__((noreturn)) void reset_to_flash(void)
{
    trace_step(8u);
    console_forget_pc();
    rwdt_set(RWDT_ACT_CHIP, RWDT_HZ / 100u, RWDT_ACT_CHIP, RWDT_HZ / 100u);
    wait_us(500000u);
    reset_core();
}

static __attribute__((noreturn)) void reset_to_download(void)
{
    R(RTC_CNTL_OPTION1_REG) |= RTC_CNTL_FORCE_DOWNLOAD_BOOT;
    reset_core();
}

/* --- Console ------------------------------------------------------------------------------------------------------ */

#ifdef IMAGE_ON_QEMU
/* The emulator: it has no USB serial block. */
#define UART0_FIFO   0x60000000u
#define UART0_STATUS 0x6000001Cu
static void console_init(void) { }
static void console_forget_pc(void) { }
static bool console_pc(void) { return true; }
static bool console_put(const char *s, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        R(UART0_FIFO) = (uint8_t)s[i];
    }
    return true;
}
static int console_get(void)
{
    return (R(UART0_STATUS) & 0x3FFu) != 0u ? (int)(R(UART0_FIFO) & 0xFFu) : -1;
}
#else
/* The ROM may have loaded the image through the other USB block (OTG), which then owns the only USB transceiver.
 * Giving it to the serial/JTAG block with the pull-up off for a while is an unplug and a plug for the PC. */
static void console_init(void)
{
    const uint32_t otg = RTC_CNTL_SW_HW_USB_PHY_SEL | RTC_CNTL_SW_USB_PHY_SEL;
    R(SYSTEM_PERIP_CLK_EN1_REG) |= SYSTEM_USB_DEVICE_CLK_EN;
    R(SYSTEM_PERIP_RST_EN1_REG) &= ~SYSTEM_USB_DEVICE_RST;
    if ((R(RTC_CNTL_USB_CONF_REG) & otg) == otg) {
        const uint32_t pulls = USB_SERIAL_JTAG_DP_PULLUP | USB_SERIAL_JTAG_DM_PULLUP | USB_SERIAL_JTAG_DP_PULLDOWN |
                               USB_SERIAL_JTAG_DM_PULLDOWN;
        uint32_t conf = R(USB_SERIAL_JTAG_CONF0_REG) &
                        ~(pulls | USB_SERIAL_JTAG_PHY_SEL | USB_SERIAL_JTAG_EXCHG_PINS |
                          USB_SERIAL_JTAG_EXCHG_PINS_OVERRIDE | USB_SERIAL_JTAG_VREF_OVERRIDE);
        conf |= USB_SERIAL_JTAG_USB_PAD_ENABLE;
        wait_us(100000u);    /* the loader's last answer leaves */
        R(USB_SERIAL_JTAG_CONF0_REG) = conf | USB_SERIAL_JTAG_PAD_PULL_OVERRIDE;
        R(RTC_CNTL_USB_CONF_REG) = RTC_CNTL_SW_HW_USB_PHY_SEL;
        R(SYSTEM_PERIP_RST_EN0_REG) |= SYSTEM_USB_RST;
        wait_us(200000u);
        conf = (conf & ~USB_SERIAL_JTAG_PAD_PULL_OVERRIDE) | USB_SERIAL_JTAG_DP_PULLUP;
        R(USB_SERIAL_JTAG_CONF0_REG) = conf;
    }
}

/* The block keeps the serial lines the PC last set across a reset of the chip, and they can choose the ROM's loader.
 * Unplugged, then held in reset, it has forgotten them when the chip starts again. */
static void console_forget_pc(void)
{
    uint32_t conf = R(USB_SERIAL_JTAG_CONF0_REG) & ~(USB_SERIAL_JTAG_DP_PULLUP | USB_SERIAL_JTAG_DM_PULLUP);
    R(USB_SERIAL_JTAG_CONF0_REG) = conf | USB_SERIAL_JTAG_PAD_PULL_OVERRIDE;
    wait_us(50000u);
    R(SYSTEM_PERIP_RST_EN1_REG) |= SYSTEM_USB_DEVICE_RST;
}

/* The PC sends a frame every millisecond while the cable is there. */
static bool console_pc(void)
{
    if ((R(USB_SERIAL_JTAG_INT_RAW_REG) & USB_SERIAL_JTAG_SOF_INT_RAW) == 0u) {
        return false;
    }
    R(USB_SERIAL_JTAG_INT_CLR_REG) = USB_SERIAL_JTAG_SOF_INT_CLR;
    return true;
}

/* At most one packet of 64 bytes; false when the PC has not taken the last one. */
static bool console_put(const char *s, uint32_t n)
{
    if ((R(USB_SERIAL_JTAG_EP1_CONF_REG) & USB_SERIAL_JTAG_SERIAL_IN_EP_DATA_FREE) == 0u) {
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        R(USB_SERIAL_JTAG_EP1_REG) = (uint8_t)s[i];
    }
    R(USB_SERIAL_JTAG_EP1_CONF_REG) = USB_SERIAL_JTAG_WR_DONE;
    return true;
}

static int console_get(void)
{
    return (R(USB_SERIAL_JTAG_EP1_CONF_REG) & USB_SERIAL_JTAG_SERIAL_OUT_EP_DATA_AVAIL) != 0u
               ? (int)(R(USB_SERIAL_JTAG_EP1_REG) & 0xFFu)
               : -1;
}
#endif

/* The levels up to 5: a report prints from level 4. */
static uint32_t log_lock(void)
{
    uint32_t ps;
    __asm__ volatile("rsil %0, 5" : "=a"(ps) : : "memory");
    while (atomic_exchange_explicit(&g_log_lock, 1u, memory_order_acquire) != 0u) {
    }
    return ps;
}

static void log_unlock(uint32_t ps)
{
    atomic_store_explicit(&g_log_lock, 0u, memory_order_release);
    __asm__ volatile("wsr.ps %0\n\trsync" : : "a"(ps) : "memory");
}

void image_print(const char *s)
{
    uint32_t ps = log_lock();
    while (*s != 0 && g_log_len < LOG_BYTES) {
        g_log[g_log_len++] = *s++;
    }
    log_unlock(ps);
}

void image_printf(const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(buf, sizeof buf, fmt, ap);
    va_end(ap);
    image_print(buf);
}

static void log_drain(void)
{
    uint32_t n = g_log_len - g_log_sent;
    if (n != 0u) {
        n = n > 63u ? 63u : n;
        if (console_put(g_log + g_log_sent, n)) {
            g_log_sent += n;
        }
    }
}

/* --- Commands ----------------------------------------------------------------------------------------------------- */

__attribute__((noinline)) static uint32_t irq_recurse(uint32_t n)
{
    volatile uint32_t pad[8];
    pad[0] = n;
    return (n != UINT32_MAX ? irq_recurse(n + 1u) : 0u) + pad[0];
}

static void overflow_handler(void)
{
    (void)irq_recurse(0u);
}

static bool same(const char *a, const char *b)
{
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return *a == *b;
}

static void command(const char *line)
{
    if (same(line, "log")) {
        g_log_sent = 0u;
    } else if (same(line, "reboot")) {
        reset_to_flash();
    } else if (same(line, "reboot download")) {
        reset_to_download();
    } else if (same(line, "fault bad")) {
        volatile uintptr_t nowhere = 16u;
        *(volatile uint32_t *)nowhere = 0u;
    } else if (same(line, "fault illegal")) {
        __asm__ volatile("ill");
    } else if (same(line, "fault hang")) {
        (void)dsched_port_irq_off();
        for (;;) {
        }
    } else if (same(line, "fault irqstack")) {
        /* The switch line, which every core has, with another handler. */
        dsched_xtensa_irq_handler(5u, overflow_handler);
        dsched_xtensa_irq_enable(5u);
        R(INTERRUPT_CORE0_CPU_INTR_FROM_CPU_2_MAP_REG) = 5u;
        R(SYSTEM_CPU_INTR_FROM_CPU_2_REG) = 1u;
    } else if (*line != 0) {
        image_print("commands: log, reboot (to DuneOS), reboot download, fault bad|illegal|hang|irqstack\r\n");
    }
}

static void console_poll(void)
{
    static char line[32];
    static uint32_t len;
    int c;
    log_drain();
    while ((c = console_get()) >= 0) {
        g_last_rx = image_wall_us();
        if (c == '\r' || c == '\n') {
            line[len] = 0;
            len = 0u;
            command(line);
        } else if (len + 1u < sizeof line) {
            line[len++] = (char)c;
        }
    }
}

void image_beat(unsigned core)
{
    g_beats[core]++;
}

void image_poll(void)
{
    static uint32_t seen[2];
    console_poll();
    uint64_t now = image_wall_us();
    if (console_pc()) {
        g_last_sof = now;
    }
    if (now - g_last_sof > NO_PC_US || (g_finished && now - g_last_rx > IDLE_US)) {
        reset_to_flash();
    }
    if (now - g_last_feed < FEED_US) {
        return;
    }
    if (g_beats[0] != seen[0] && (g_cores < 2u || g_beats[1] != seen[1])) {
        seen[0] = g_beats[0];
        seen[1] = g_beats[1];
        g_last_feed = now;
        rwdt_feed();
    }
}

void image_doing(const char *what)
{
    g_doing = what;
    trace_text(TRACE->doing, sizeof TRACE->doing, what);
}

void image_finished(void)
{
    trace_step(6u);
    g_last_rx = image_wall_us();
    g_finished = true;
}

/* --- Reports --------------------------------------------------------------------------------------------------------- */

static const dsched_xtensa_fault_t *volatile g_stopped[2];
static _Atomic uint32_t g_reporter;

static bool in_ram(uint32_t a)
{
    return a >= 0x3FC88000u && a < 0x3FCF0000u && (a & 3u) == 0u;
}

/* The callers, from the register file as long as their windows were there, then from the stack: a frame's a0 and a1 are
 * saved 16 bytes below its callee's stack pointer. */
static void print_callers(const dsched_xtensa_fault_t *f)
{
    uint32_t a0 = f->ar[0];
    uint32_t sp = f->ar[1];
    unsigned wb = f->windowbase & 15u;
    unsigned back = 0u;
    bool live = true;
    image_print("  called from");
    for (unsigned i = 0; i < 12u && (a0 >> 30) != 0u; i++) {
        image_printf(" %08x", (unsigned)((a0 & 0x3FFFFFFFu) | 0x40000000u));
        back += a0 >> 30;
        if (live && back < 16u && ((f->windowstart >> ((wb - back) & 15u)) & 1u) != 0u) {
            a0 = f->ar[(64u - 4u * back) & 63u];
            sp = f->ar[(65u - 4u * back) & 63u];
        } else {
            live = false;
            if (!in_ram(sp) || !in_ram(sp - 16u)) {
                break;
            }
            a0 = R(sp - 16u);
            sp = R(sp - 12u);
        }
    }
    image_print("\r\n");
}

static void print_fault(unsigned core, const dsched_xtensa_fault_t *f)
{
    if (f == NULL) {
        image_printf("core %u did not answer\r\n", core);
        return;
    }
    static const char *const kinds[] = { "level 0", "level 1", "level 2", "level 3", "level 4", "level 5", "debug", "NMI",
                                         "exception in a task", "exception in a handler", "exception in an exception" };
    image_printf("core %u: %s, cause %u, pc %08x ps %08x vaddr %08x\r\n", core, kinds[f->kind <= 10u ? f->kind : 0u],
                 (unsigned)f->cause, (unsigned)f->pc, (unsigned)f->ps, (unsigned)f->vaddr);
    for (unsigned i = 0; i < 16u; i += 4u) {
        image_printf("  a%02u %08x %08x %08x %08x\r\n", i, (unsigned)f->ar[i], (unsigned)f->ar[i + 1u],
                     (unsigned)f->ar[i + 2u], (unsigned)f->ar[i + 3u]);
    }
    print_callers(f);
}

/* The first core to stop calls the other one here and prints both. Nobody feeds the watchdog any more: its next stage
 * resets the chip, at most 13 s after the stop. Nothing else is touched. */
void dsched_xtensa_fatal(const dsched_xtensa_fault_t *f)
{
    unsigned me = dsched_port_core_id();
    g_stopped[me] = f;
    uint32_t none = 0u;
    if (!atomic_compare_exchange_strong(&g_reporter, &none, me + 1u)) {
        for (;;) {
        }
    }
    bool hang = f->kind == 4u;
    trace_step(7u);
    TRACE->fault_pc = f->pc;
    TRACE->fault_cause = (f->kind << 8) | f->cause;
    if (g_cores > 1u) {
        R(SYSTEM_CPU_INTR_FROM_CPU_3_REG) = 1u;
        uint64_t end = image_wall_us() + 100000u;
        while (g_stopped[1u - me] == NULL && image_wall_us() < end) {
        }
    }
    image_printf("\r\n=== %s REPORT ===\r\nimage %s, doing: %s\r\n", hang ? "HANG" : "FAULT", image_name, g_doing);
    print_fault(me, f);
    if (g_cores > 1u) {
        print_fault(1u - me, g_stopped[1u - me]);
    }
    image_print("=== END, back to DuneOS ===\r\n");
    uint64_t end = image_wall_us() + REPORT_US;
    while (image_wall_us() < end) {
        log_drain();
    }
    reset_core();
}

/* A panic is made a fault, so that its report has the callers. */
void dsched_xtensa_report(const char *why)
{
    image_printf("panic on core %u: %s\r\n", (unsigned)dsched_port_core_id(), why);
    __asm__ volatile("ill");
}

void image_describe(void)
{
    dsched_xtensa_describe(dsched_port_core_id(), image_printf);
}

/* --- Start -------------------------------------------------------------------------------------------------------------- */

static void core_setup(unsigned core, uint8_t *stack)
{
    uint32_t bank = core * (INTERRUPT_CORE1_MAC_INTR_MAP_REG - INTERRUPT_CORE0_MAC_INTR_MAP_REG);
    dsched_xtensa_core_init(core, (uint32_t)(uintptr_t)stack, (uint32_t)(uintptr_t)stack + IRQ_STACK,
                            (uint32_t)(uintptr_t)(g_fatal_stack[core] + FATAL_STACK));
    dsched_esp32s3_core_irqs();
    R(INTERRUPT_CORE0_RTC_CORE_INTR_MAP_REG + bank) = LINE_FATAL;
    R(INTERRUPT_CORE0_CPU_INTR_FROM_CPU_3_MAP_REG + bank) = LINE_FATAL;
    dsched_xtensa_irq_enable(LINE_FATAL);
}

static uint32_t measured_mhz(void)
{
    uint32_t c0, c1;
    uint64_t end = image_wall_us() + 10000u;
    __asm__ volatile("rsr.ccount %0" : "=a"(c0));
    while (image_wall_us() < end) {
    }
    __asm__ volatile("rsr.ccount %0" : "=a"(c1));
    return (c1 - c0 + 5000u) / 10000u;
}

/* 80 MHz from the PLL that USB already needs, the speed ESP-IDF's bootloader uses with the voltage the chip starts at. */
static void clock_80mhz(void)
{
    R(SYSTEM_CPU_PER_CONF_REG) = (R(SYSTEM_CPU_PER_CONF_REG) & ~SYSTEM_CPUPERIOD_SEL_M) | SYSTEM_PLL_FREQ_SEL;
    R(SYSTEM_SYSCLK_CONF_REG) = (R(SYSTEM_SYSCLK_CONF_REG) & ~(SYSTEM_SOC_CLK_SEL_M | SYSTEM_PRE_DIV_CNT_M)) |
                                (1u << SYSTEM_SOC_CLK_SEL_S);
}

void image_start0(void)
{
    /* First, so that nothing below can leave the board waiting for a hand. */
    trace_t before = *TRACE;
    uint32_t wdt0 = R(TIMG_WDTCONFIG0_REG(0)), wdt1 = R(TIMG_WDTCONFIG0_REG(1)), rwdt0 = R(RTC_CNTL_WDTCONFIG0_REG);
    watchdogs_off();
    rwdt_arm();
    uint32_t option1 = R(RTC_CNTL_OPTION1_REG);
    R(RTC_CNTL_OPTION1_REG) = option1 & ~RTC_CNTL_FORCE_DOWNLOAD_BOOT;
    uint32_t cause = R(RTC_CNTL_RESET_STATE_REG) & RTC_CNTL_RESET_CAUSE_PROCPU;
    TRACE->magic = TRACE_MAGIC;
    TRACE->cause = cause;
    TRACE->fault_pc = TRACE->fault_cause = 0u;
    trace_text(TRACE->image, sizeof TRACE->image, image_name);
    trace_text(TRACE->doing, sizeof TRACE->doing, "");
    trace_step(1u);
    for (uint32_t *p = image_bss; p < image_bss_end; p++) {
        *p = 0u;
    }
    R(EXTMEM_ICACHE_CTRL_REG) &= ~EXTMEM_ICACHE_ENABLE;
    R(EXTMEM_DCACHE_CTRL_REG) &= ~EXTMEM_DCACHE_ENABLE;
    uint32_t clk0 = R(SYSTEM_SYSCLK_CONF_REG), per0 = R(SYSTEM_CPU_PER_CONF_REG), usb0 = R(RTC_CNTL_USB_CONF_REG);
    dsched_esp32s3_clock_init();
    core_setup(0u, image_stack0);
    uint32_t mhz0 = measured_mhz();
    trace_step(2u);
    clock_80mhz();
    uint32_t mhz1 = measured_mhz();
    trace_step(3u);
    console_init();
    trace_step(4u);
    g_last_sof = g_last_rx = g_last_feed = image_wall_us();
    for (void (**f)(void) = image_ctors; f < image_ctors_end; f++) {
        (*f)();
    }
    image_printf("\r\nDuneOS test image, ESP32-S3\r\nimage %s, built %s %s\r\n", image_name, __DATE__, __TIME__);
    if (before.magic == TRACE_MAGIC && before.step < sizeof g_steps / sizeof g_steps[0]) {
        before.image[sizeof before.image - 1u] = before.doing[sizeof before.doing - 1u] = 0;
        image_printf("previous image: %s, last step: %s, doing: %s, fault %03x at %08x, started by reset cause %u\r\n",
                     before.image, g_steps[before.step], before.doing, (unsigned)before.fault_cause,
                     (unsigned)before.fault_pc, (unsigned)before.cause);
    }
    image_printf("reset cause %u, strapping %02x, SYSCLK %08x, CPU_PER %08x, USB %08x, OPTION1 %08x\r\n", (unsigned)cause,
                 (unsigned)R(GPIO_STRAP_REG), (unsigned)clk0, (unsigned)per0, (unsigned)usb0, (unsigned)option1);
    image_printf("watchdogs found: TIMG0 %08x, TIMG1 %08x, RTC %08x\r\n", (unsigned)wdt0, (unsigned)wdt1, (unsigned)rwdt0);
    image_printf("clock: %u MHz from the ROM, now %u MHz\r\n", (unsigned)mhz0, (unsigned)mhz1);
    image_describe();
    trace_step(5u);
    image_main();
}

void image_start1(void)
{
    core_setup(1u, image_stack1);
    image_describe();
    image_core1_main();
}

void image_start_core1(void)
{
    g_beats[1]++;
    g_cores = 2u;
    dsched_esp32s3_start_core1(image_entry1);
}
