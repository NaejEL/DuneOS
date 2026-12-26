/*
 * bringup_main.c — image 0 of a board session (SPEC-SCHED-02): one line for each thing QEMU could not show, printed
 * before any suite runs, so that a failing suite is never the first news. Both cores start through the boot ROM with
 * the processor's port and the RP2350 half under them and the contract suite's stand-in for the scheduler core, which
 * counts the interrupts the port delivers. No scheduler runs: the checks are plain code on two cores.
 * The last line is "bringup PASSED" or "bringup FAILED". Built by `dbt flash kernel --ram --conformance=bringup`.
 */
#include <stdarg.h>
#include <stdint.h>

#include "bare.h"
#include "bare_fmt.h"
#include "board_common.h"
#include "board_port.h"
#include "contract.h"
#include "duneos/dsched.h"
#include "rp2350_sio.h"

#define TIMER0_TIMERAWL 0x400b0028u
#define LOCK_ROUNDS 50000u
#define WAIT_US 200000u

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_handoff_misses_allowed = 0u;
const unsigned contract_lock_iters = 100000u;
const int contract_timer_unmask_sync = 1;

#ifdef __riscv
#define EXCLUSIVES_NAME "exclusive contention"
#define WFI_NAME "WFI woken with interrupts masked"
#define WFI_WAITING "bringup WFI with interrupts masked: waiting (a reset here is the failure)\r\n"
#else
#define EXCLUSIVES_NAME "exclusive contention, EXTEXCLALL on"
#define WFI_NAME "WFI woken with PRIMASK set"
#define WFI_WAITING "bringup WFI with PRIMASK set: waiting (a reset here is the failure)\r\n"
#endif

static volatile uint32_t g_cmd;
static volatile uint32_t g_c1_alive;
static volatile uint32_t g_c1_lock_done;
static volatile uint32_t g_shared;
static int g_failed;

static void bare_vformat_args(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(out, cap, fmt, ap);
    va_end(ap);
}

static uint32_t raw_us(void)
{
    return *(volatile uint32_t *)(uintptr_t)TIMER0_TIMERAWL;
}

static void beat(void)
{
    bare_core_beat((unsigned)dsched_port_core_id());
    if (dsched_port_core_id() == 0u) {
        bare_usb_poll();
        bare_status_poll();
    }
}

static int wait_for(volatile uint32_t *v, uint32_t above)
{
    uint32_t t0 = raw_us();
    while (*v <= above) {
        beat();
        if (raw_us() - t0 > WAIT_US) {
            return 0;
        }
    }
    return 1;
}

static void verdict(const char *name, int ok, const char *detail)
{
    bare_printf("bringup %s: %s%s%s\r\n", name, ok ? "ok" : "FAIL", detail[0] != 0 ? " " : "", detail);
    if (!ok) {
        g_failed++;
    }
}

const char *bare_image_name(void)
{
    return "bringup";
}

void contract_puts(const char *s)
{
    bare_print(s);
}

void contract_exit(int rc)
{
    bare_status_set(rc == 0 ? BARE_STATE_PASSED : BARE_STATE_FAILED);
    for (;;) {
        beat();
    }
}

void contract_clock_set(uint64_t now_us)
{
    (void)now_us;
}

uint64_t contract_wall_us(void)
{
    return raw_us();
}

void contract_hang_dump(void)
{
}

void contract_run(unsigned core)
{
    (void)core;
    for (;;) {
    }
}

void contract_partner_loop(unsigned core)
{
    (void)core;
    for (;;) {
    }
}

void contract_switch_point(void)
{
}

unsigned contract_regs_round(unsigned seed)
{
    return seed;
}

/* --- The checks -------------------------------------------------------------------------------------------- */

static void check_alive(void)
{
    bare_run_test("both cores alive");
    verdict("both cores alive", wait_for(&g_c1_alive, 0u), "");
}

/* MTIME against TIMER0 over the same stretch: both count 1 us ticks of the system tick, so this shows the tick source
 * is the one the clock setup chose and that MTIME is running at all; the crystal itself is the bare image's clock
 * report. */
static void check_mtime(void)
{
    bare_run_test("MTIME at 1 us");
    uint64_t m0 = dsched_port_now_us();
    uint32_t t0 = raw_us();
    while (raw_us() - t0 < 20000u) {
        beat();
    }
    uint64_t m1 = dsched_port_now_us();
    uint32_t t1 = raw_us();
    uint32_t dm = (uint32_t)(m1 - m0);
    uint32_t dt = t1 - t0;
    int ok = dm > dt - dt / 100u && dm < dt + dt / 100u;
    char d[64];
    bare_vformat_args(d, sizeof d, "MTIME %u us, TIMER0 %u us in the same stretch", dm, dt);
    verdict("MTIME at 1 us", ok, d);
}

static void check_doorbells(void)
{
    bare_run_test("one doorbell each way");
    uint32_t n1 = contract_ipi_calls[1];
    dsched_port_ipi(1u);
    int a = wait_for(&contract_ipi_calls[1], n1);
    uint32_t n0 = contract_ipi_calls[0];
    g_cmd = 1u;
    int b = wait_for(&contract_ipi_calls[0], n0);
    char d[48];
    bare_vformat_args(d, sizeof d, "0 to 1 %s, 1 to 0 %s", a ? "yes" : "no", b ? "yes" : "no");
    verdict("one doorbell each way", a && b, d);
}

static void check_exclusives(void)
{
    bare_run_test("exclusive contention");
    g_cmd = 2u;
    for (uint32_t i = 0; i < LOCK_ROUNDS; i++) {
        dsched_port_lock();
        g_shared++;
        dsched_port_unlock();
        if ((i & 0x3FFu) == 0u) {
            beat();
        }
    }
    int done = wait_for(&g_c1_lock_done, 0u);
    char d[48];
    bare_vformat_args(d, sizeof d, "counted %u of %u", (unsigned)g_shared, 2u * LOCK_ROUNDS);
    verdict(EXCLUSIVES_NAME, done && g_shared == 2u * LOCK_ROUNDS, d);
}

static void check_wfi(void)
{
    bare_run_test(WFI_NAME);
    uint32_t n = contract_timer_calls[0];
    dsched_irq_t s = dsched_port_irq_off();
    dsched_port_timer_arm(dsched_port_now_us() + 1000u);
    bare_print(WFI_WAITING);
    dsched_port_idle_wait();
    dsched_port_irq_restore(s);
    verdict(WFI_NAME, contract_timer_calls[0] == n + 1u, "");
}

#ifndef __riscv
/* A fault with no frame: the process stack pointer sits 16 bytes above its limit and an SVC needs 32, so the entry
 * cannot stack. The main stack is untouched, the handler records what the hardware said and resumes the check by an
 * exception return to thread mode on the main stack with a frame it builds itself. */
static volatile uint32_t g_fault_cfsr;
static volatile uint32_t g_fault_seen;

void bringup_fault_c(void)
{
    g_fault_cfsr = DSCHED_ARM_SCS(DSCHED_ARM_CFSR);
    DSCHED_ARM_SCS(DSCHED_ARM_CFSR) = g_fault_cfsr;
    /* The fault pre-empted the SVC, which stays pending and would be taken on the return (Armv8-M B3, exceptions
     * during entry): SHCSR.SVCALLPENDED, bit 15. */
    DSCHED_ARM_SCS(DSCHED_ARM_SHCSR) &= ~(1u << 15);
    g_fault_seen = 1u;
}

extern void bringup_fault_entry(void);
extern void bringup_psplim_probe(uint32_t limit, uint32_t sp);

__asm__(
    ".syntax unified\n"
    ".thumb\n"
    ".thumb_func\n"
    ".global bringup_fault_entry\n"
    "bringup_fault_entry:\n"
    "bl bringup_fault_c\n"
    "ldr r0, =bringup_resume\n"
    "orr r0, r0, #1\n"
    "ldr r1, =0x01000000\n"
    "push {r1}\n"
    "push {r0}\n"
    "mov r0, #0\n"
    "push {r0}\n"
    "push {r0}\n"
    "push {r0}\n"
    "push {r0}\n"
    "push {r0}\n"
    "push {r0}\n"
    "ldr lr, =0xFFFFFFF9\n"
    "bx lr\n"
    ".ltorg\n"
    ".global bringup_psplim_probe\n"
    ".thumb_func\n"
    "bringup_psplim_probe:\n"
    "push {r4-r12, lr}\n"
    "mov r2, #0\n"
    "msr psplim, r2\n"
    "msr psp, r1\n"
    "msr psplim, r0\n"
    "mov r2, #2\n"
    "msr control, r2\n"
    "isb\n"
    "svc 0\n"
    "b .\n"
    ".thumb_func\n"
    "bringup_resume:\n"
    "mov r2, #0\n"
    "msr control, r2\n"
    "isb\n"
    "pop {r4-r12, pc}\n");

static uint8_t g_probe[64] __attribute__((aligned(8)));

static void check_psplim(void)
{
    bare_run_test("PSPLIM fault caught");
    arm_isr_t saved_hard = __vectors_core0[3];
    arm_isr_t saved_usage = __vectors_core0[6];
    __vectors_core0[3] = bringup_fault_entry;
    __vectors_core0[6] = bringup_fault_entry;
    DSCHED_ARM_SCS(DSCHED_ARM_SHCSR) |= 1u << 18;
    g_fault_seen = 0u;
    uint32_t limit = (uint32_t)(uintptr_t)g_probe + 16u;
    bringup_psplim_probe(limit, limit + 16u);
    __vectors_core0[3] = saved_hard;
    __vectors_core0[6] = saved_usage;
    int ok = g_fault_seen != 0u && (g_fault_cfsr & (1u << 20)) != 0u;
    char d[48];
    bare_vformat_args(d, sizeof d, "CFSR %08x", (unsigned)g_fault_cfsr);
    verdict("PSPLIM fault caught", ok, d);
}

#define CHECKS 6u
#define check_stack_limit check_psplim
#else
/* A write one word under the limit must trap, a read there and a write one word above must not. The trap vector is
 * replaced for the time of the probe: it counts the trap and skips the instruction. */
static volatile uint32_t g_guard_traps;
static volatile uint32_t g_guard_cause;
void bringup_guard_trap(void);

__asm__(
    ".section .text.bringup_guard_trap,\"ax\"\n"
    ".balign 4\n"
    ".global bringup_guard_trap\n"
    "bringup_guard_trap:\n"
    "csrw mscratch, t0\n"
    "csrr t0, mepc\n"
    "addi t0, t0, 4\n"
    "csrw mepc, t0\n"
    "csrr t0, mscratch\n"
    "addi t0, t0, 1\n"
    "mret\n");

/* Returns how many times the probe trapped. */
static uint32_t guard_probe(volatile uint32_t *at, int write)
{
    register uint32_t traps __asm__("t0") = 0u;
    uint32_t vectors;
    uint32_t cpu;
    dsched_irq_t s = dsched_port_irq_off();
    __asm__ volatile("csrr %0, mscratch\n\tcsrrw %1, mtvec, %2" : "=&r"(cpu), "=r"(vectors) : "r"(bringup_guard_trap));
    if (write) {
        __asm__ volatile(".option push\n\t.option norvc\n\tsw zero, 0(%1)\n\t.option pop" : "+r"(traps) : "r"(at)
                         : "memory");
    } else {
        uint32_t v;
        __asm__ volatile(".option push\n\t.option norvc\n\tlw %1, 0(%2)\n\t.option pop" : "+r"(traps), "=&r"(v)
                         : "r"(at) : "memory");
    }
    uint32_t cause;
    __asm__ volatile("csrr %0, mcause\n\tcsrw mtvec, %1\n\tcsrw mscratch, %2" : "=&r"(cause) : "r"(vectors), "r"(cpu));
    if (traps != 0u) {
        g_guard_cause = cause;
    }
    dsched_port_irq_restore(s);
    return traps;
}

static uint32_t g_probe[2u * DSCHED_RV_GUARD / 4u] __attribute__((aligned(DSCHED_RV_GUARD)));

static void check_guard(void)
{
    bare_run_test("stack guard fault caught");
    const uint32_t words = DSCHED_RV_GUARD / 4u;
    /* As the port leaves it before the first task: TinyUSB writes to address 0 for endpoint 0. */
    uint32_t rom = guard_probe((volatile uint32_t *)0, 1);
    uint32_t zone;
    __asm__ volatile("csrrw %0, pmpaddr0, %1" : "=r"(zone) : "r"(((uint32_t)(uintptr_t)g_probe >> 2) | (DSCHED_RV_GUARD / 8u - 1u)));
    uint32_t first = guard_probe(&g_probe[0], 1);
    uint32_t last = guard_probe(&g_probe[words - 1u], 1);
    uint32_t read = guard_probe(&g_probe[words - 1u], 0);
    uint32_t above = guard_probe(&g_probe[words], 1);
    __asm__ volatile("csrw pmpaddr0, %0" : : "r"(zone));
    char d[80];
    bare_vformat_args(d, sizeof d, "write in %u %u, read in %u, write above %u, at 0 %u, MCAUSE %u", first, last, read,
                      above, rom, g_guard_cause);
    verdict("stack guard fault caught", first == 1u && last == 1u && read == 0u && above == 0u && rom == 0u && g_guard_cause == 7u,
            d);
}

/* What the port's switch request rests on: an interrupt forced by the core itself is taken before the next
 * instruction, once, and one forced while masked is taken by the instruction that unmasks. */
#define FORCED_IRQ 47u
static volatile uint32_t g_forced;

static void forced_irq(void)
{
    g_forced++;
}

static void check_forced(void)
{
    bare_run_test("forced interrupt at once");
    const uint32_t bit = (1u << (16u + FORCED_IRQ % 16u)) | (FORCED_IRQ / 16u);
    rv_irq_table[FORCED_IRQ] = forced_irq;
    __asm__ volatile("csrs 0xbe0, %0" : : "r"(bit));
    uint32_t bad = 0u;
    for (uint32_t i = 0; i < 1000u; i++) {
        uint32_t n = g_forced;
        __asm__ volatile("csrs 0xbe2, %0" : : "r"(bit) : "memory");
        bad += g_forced != n + 1u;
        dsched_irq_t s = dsched_port_irq_off();
        __asm__ volatile("csrs 0xbe2, %0" : : "r"(bit) : "memory");
        bad += g_forced != n + 1u;
        dsched_port_irq_restore(s);
        bad += g_forced != n + 2u;
    }
    char d[48];
    bare_vformat_args(d, sizeof d, "%u late or lost of 2000", bad);
    verdict("forced interrupt at once", bad == 0u, d);
}

#define CHECKS 7u
static void check_stack_limit(void)
{
    check_guard();
    check_forced();
}
#endif

static void run_checks(void)
{
    bare_print("bringup: image 0, before any suite\r\n");
    check_alive();
    check_mtime();
    check_doorbells();
    check_exclusives();
    check_wfi();
    check_stack_limit();
    bare_printf("bringup %s\r\n", g_failed == 0 ? "PASSED" : "FAILED");
    g_cmd = 99u;
    bare_run_end(CHECKS, (uint32_t)g_failed);
    contract_exit(g_failed);
}

/* --- Start ------------------------------------------------------------------------------------------------- */

static void core1_main(void)
{
    BOARD_CORE1_SETUP();
    board_describe(1u);
    BOARD_IRQS_ON();
    g_c1_alive = 1u;
    for (;;) {
        bare_core_beat(1u);
        if (g_cmd == 1u) {
            g_cmd = 0u;
            dsched_port_ipi(0u);
        } else if (g_cmd == 2u) {
            g_cmd = 0u;
            for (uint32_t i = 0; i < LOCK_ROUNDS; i++) {
                dsched_port_lock();
                g_shared++;
                dsched_port_unlock();
            }
            g_c1_lock_done = 1u;
        }
    }
}

void bare_main(void)
{
    BOARD_CORE0_SETUP();
    bare_run_begin();
    board_describe(0u);
    bare_status_set(BARE_STATE_RUNNING);
    dsched_rp2350_clock_init();
    bare_core_register(1u);
    if (BOARD_START_CORE1(core1_main) != 0) {
        bare_print("core 1 did not answer the boot ROM\r\n");
    }
    BOARD_IRQS_ON();
    run_checks();
    for (;;) {
    }
}
