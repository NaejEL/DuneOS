/*
 * bringup_main.c — image 0 of a board session (SPEC-SCHED-02): one line for each thing QEMU could not show, printed
 * before any suite runs, so that a failing suite is never the first news. Both cores start through the boot ROM with
 * the Cortex-M33 port and the RP2350 half under them and the contract suite's stand-in for the scheduler core, which
 * counts the interrupts the port delivers. No scheduler runs: the checks are plain code on two cores.
 * The last line is "bringup PASSED" or "bringup FAILED". Built by `dbt flash kernel --ram --conformance=bringup`.
 */
#include <stdarg.h>
#include <stdint.h>

#include "arm_cpu.h"
#include "bare.h"
#include "bare_fmt.h"
#include "board_common.h"
#include "contract.h"
#include "duneos/dsched.h"
#include "dsched_armv8m.h"
#include "dsched_rp2350.h"
#include "rp2350_sio.h"

void dsched_rp2350_install_vectors(void (**table)(void));

#define INTERRUPT_STACK 4096u
#define TIMER0_TIMERAWL 0x400b0028u
#define LOCK_ROUNDS 50000u
#define WAIT_US 200000u

const int contract_lock_handoff_required = 1;
const unsigned contract_lock_handoff_misses_allowed = 0u;
const unsigned contract_lock_iters = 100000u;
const int contract_timer_unmask_sync = 1;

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
    verdict("exclusive contention, EXTEXCLALL on", done && g_shared == 2u * LOCK_ROUNDS, d);
}

static void check_wfi(void)
{
    bare_run_test("WFI woken with PRIMASK set");
    uint32_t n = contract_timer_calls[0];
    dsched_irq_t s = dsched_port_irq_off();
    dsched_port_timer_arm(dsched_port_now_us() + 1000u);
    bare_print("bringup WFI with PRIMASK set: waiting (a reset here is the failure)\r\n");
    dsched_port_idle_wait();
    dsched_port_irq_restore(s);
    verdict("WFI woken with PRIMASK set", contract_timer_calls[0] == n + 1u, "");
}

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

static void run_checks(void)
{
    bare_print("bringup: image 0, before any suite\r\n");
    check_alive();
    check_mtime();
    check_doorbells();
    check_exclusives();
    check_wfi();
    check_psplim();
    bare_printf("bringup %s\r\n", g_failed == 0 ? "PASSED" : "FAILED");
    g_cmd = 99u;
    bare_run_end(6u, (uint32_t)g_failed);
    contract_exit(g_failed);
}

/* --- Start ------------------------------------------------------------------------------------------------- */

static void core_setup(unsigned core, arm_isr_t *vectors, uint32_t stack_top)
{
    arm_core_init(vectors);
    dsched_arm_core_init(core, stack_top - INTERRUPT_STACK + 32u);
    dsched_rp2350_core_irqs();
}

static void core1_main(void)
{
    core_setup(1u, __vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1);
    board_describe(1u);
    arm_cpsie();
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
    arm_cpsid();
    dsched_rp2350_install_vectors((void (**)(void))__vectors_core0);
    for (unsigned i = 0; i < ARM_VECTOR_COUNT; i++) {
        __vectors_core1[i] = __vectors_core0[i];
    }
    __vectors_core1[0] = (arm_isr_t)&__stack_top_core1;
    core_setup(0u, __vectors_core0, (uint32_t)(uintptr_t)&__stack_top_core0);
    bare_run_begin();
    board_describe(0u);
    bare_status_set(BARE_STATE_RUNNING);
    dsched_rp2350_clock_init();
    bare_core_register(1u);
    if (dsched_rp2350_start_core1((uint32_t)(uintptr_t)__vectors_core1, (uint32_t)(uintptr_t)&__stack_top_core1,
                                  (uint32_t)(uintptr_t)core1_main | 1u) != 0) {
        bare_print("core 1 did not answer the boot ROM\r\n");
    }
    arm_cpsie();
    run_checks();
    for (;;) {
    }
}
