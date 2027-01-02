/*
 * bringup_main.c — one line for each thing the emulator cannot show, before any suite runs, so that a failing suite is
 * never the first news. Both cores run plain code over the port, with the contract suite's stand-in for the scheduler
 * core, which counts the interrupts the port delivers. The last line is "bringup PASSED" or "bringup FAILED".
 */
#include <alloca.h>

#include "image_regs.h"

#include "bare_fmt.h"
#include "contract.h"
#include "duneos/dsched.h"
#include "image.h"

#define R(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define LOCK_ROUNDS 50000u
#define WAIT_US     200000u

const char image_name[] = "bringup";

static volatile uint32_t g_order;       /* what core 0 asks of core 1: 1 to 4, then back to 0 */
static volatile uint32_t g_answer;
static volatile uint32_t g_shared;
static int g_failed;

#define RSR(name) ({ uint32_t v_; __asm__ volatile("rsr." #name " %0" : "=a"(v_)); v_; })
#define USER_REG(name) ({ uint32_t v_; __asm__ volatile("rur." #name " %0" : "=a"(v_)); v_; })

static void verdict(const char *name, bool ok, const char *fmt, ...)
{
    char detail[120];
    va_list ap;
    va_start(ap, fmt);
    bare_vformat(detail, sizeof detail, fmt, ap);
    va_end(ap);
    image_printf("bringup %s: %s %s\r\n", name, ok ? "ok" : "FAIL", detail);
    g_failed += ok ? 0 : 1;
}

static bool wait_above(volatile uint32_t *v, uint32_t above)
{
    uint64_t end = image_wall_us() + WAIT_US;
    while (*v <= above) {
        image_beat(0u);
        image_poll();
        if (image_wall_us() > end) {
            return false;
        }
    }
    return true;
}

/* Runs order `n` on core 1 and returns its answer; 0 when it does not come. */
static uint32_t ask(uint32_t n)
{
    g_answer = 0u;
    g_order = n;
    return wait_above(&g_answer, 0u) ? g_answer : 0u;
}

/* --- The checks, on the core that runs them. 0 is a failure. ------------------------------------------------------------ */

static uint32_t cycles_per_us(void)
{
    uint64_t t0 = dsched_port_now_us();
    uint32_t c0 = RSR(ccount);
    while (dsched_port_now_us() - t0 < 10000u) {
    }
    return (RSR(ccount) - c0 + 5000u) / 10000u;
}

/* A timer that fires while everything is masked must end the wait, and be served inside it. */
static uint32_t masked_wait(void)
{
    unsigned c = dsched_port_core_id();
    uint32_t n = contract_timer_calls[c];
    dsched_irq_t s = dsched_port_irq_off();
    dsched_port_timer_arm(dsched_port_now_us() + 1000u);
    uint64_t end = dsched_port_now_us() + 3000u;
    while (dsched_port_now_us() < end) {
    }
    bool held = contract_timer_calls[c] == n;
    dsched_port_idle_wait();
    dsched_port_irq_restore(s);
    return held && contract_timer_calls[c] == n + 1u;
}

/* Deep enough for every caller to be in memory, so that each alloca() moves a stack pointer whose caller must first be
 * brought back. */
__attribute__((noinline)) static uint32_t alloca_chain(uint32_t n)
{
    volatile uint32_t *p = alloca(16u + 16u * (n & 3u));
    p[0] = n;
    uint32_t below = n != 0u ? alloca_chain(n - 1u) : 0u;
    volatile uint32_t *q = alloca(32u);
    q[0] = below;
    return p[0] == n ? q[0] + n : 0u;
}

/* SYSCALL 0, with callers in the register file: all of them go to their stacks, and come back from there. */
__attribute__((noinline)) static uint32_t syscall_chain(uint32_t n)
{
    if (n != 0u) {
        uint32_t below = syscall_chain(n - 1u);
        __asm__ volatile("" : "+r"(below));      /* a real frame for each: no loop in its place */
        return below + n;
    }
    uint32_t zero, start, other;
    __asm__ volatile("movi a2, 0\n\tsyscall\n\tmov %0, a2\n\trsr.windowstart %1\n\tmovi a2, 7\n\tsyscall\n\tmov %2, a2"
                     : "=&r"(zero), "=&r"(start), "=&r"(other) : : "a2", "memory");
    return zero == 0u && (start & (start - 1u)) == 0u && other == 0xFFFFFFFFu ? 0u : 1000u;
}

/* The first instruction for a coprocessor traps and finds zeroed registers, even after another task left its own. */
static uint32_t first_use(void)
{
    uint32_t seen = 1u;
    for (unsigned i = 0; i < 2u; i++) {
        uint32_t before = RSR(cpenable), f, after;
        __asm__ volatile("rfr %0, f7" : "=a"(f));
        after = RSR(cpenable);
        if (before != 0u || f != 0u || after != 1u) {
            seen = 0x100u | after;
        }
        /* An interrupt that switches nothing leaves them on, with their contents. */
        __asm__ volatile("wfr f7, %0" : : "a"(0x5A5Au));
        uint32_t n = contract_timer_calls[dsched_port_core_id()];
        dsched_port_timer_arm(0u);
        while (contract_timer_calls[dsched_port_core_id()] == n) {
        }
        if (RSR(cpenable) != 1u) {
            seen = 0x300u;
        }
        __asm__ volatile("rfr %0, f7" : "=a"(f));
        if (f != 0x5A5Au) {
            seen = 0x400u;
        }
#ifndef IMAGE_ON_QEMU
        static uint32_t q[2][4] __attribute__((aligned(16)));
        uint32_t *p = q[dsched_port_core_id()];
        p[0] = p[1] = p[2] = p[3] = 0x5A5Au;
        __asm__ volatile("ee.vst.128.ip q5, %0, 0" : "+a"(p) : : "memory");
        after = RSR(cpenable);
        if (after != 9u || (p[0] | p[1] | p[2] | p[3]) != 0u || USER_REG(accx_0) != 0u) {
            seen = 0x200u | after;
        }
        p[0] = 0x5A5Au;
        __asm__ volatile("ee.vld.128.ip q5, %0, 0\n\twur.accx_0 %1" : "+a"(p) : "a"(1u));
#endif
        __asm__ volatile("wsr.cpenable %0\n\trsync" : : "a"(0u));
    }
    return seen;
}

/* --- Core 1 ----------------------------------------------------------------------------------------------------------------- */

void image_core1_main(void)
{
    __asm__ volatile("rsil a2, 0" : : : "a2");
    for (;;) {
        image_beat(1u);
        uint32_t order = g_order;
        if (order == 0u) {
            continue;
        }
        g_order = 0u;
        if (order == 1u) {
            dsched_port_ipi(0u);
        } else if (order == 2u) {
            for (uint32_t i = 0; i < LOCK_ROUNDS; i++) {
                dsched_irq_t s = dsched_port_irq_off();
                dsched_port_lock();
                g_shared++;
                dsched_port_unlock();
                dsched_port_irq_restore(s);
            }
        }
        g_answer = order == 3u ? cycles_per_us() : order == 4u ? masked_wait() : order == 5u ? first_use()
                 : order == 6u ? alloca_chain(24u) : 1u;
    }
}

/* --- Core 0 ----------------------------------------------------------------------------------------------------------------- */

static void run_checks(void)
{
    image_doing("both cores alive");
    verdict("both cores alive", ask(7u) == 1u, "");

    image_doing("clock");
    uint32_t mhz0 = cycles_per_us(), mhz1 = ask(3u);
#ifdef IMAGE_ON_QEMU
    verdict("one clock, two cores", mhz0 != 0u && mhz1 != 0u, "%u and %u cycles a us", (unsigned)mhz0, (unsigned)mhz1);
#else
    verdict("one clock, two cores", mhz0 == 80u && mhz1 == 80u, "%u and %u cycles a us", (unsigned)mhz0, (unsigned)mhz1);
#endif

    image_doing("directed interrupt");
    uint32_t n0 = contract_ipi_calls[0], n1 = contract_ipi_calls[1];
    dsched_port_ipi(1u);
    bool there = wait_above(&contract_ipi_calls[1], n1);
    (void)ask(1u);
    bool back = wait_above(&contract_ipi_calls[0], n0);
    verdict("one directed interrupt each way", there && back, "0 to 1 %s, 1 to 0 %s", there ? "yes" : "no", back ? "yes" : "no");

    image_doing("lock");
    g_answer = 0u;
    g_order = 2u;
    for (uint32_t i = 0; i < LOCK_ROUNDS; i++) {
        dsched_irq_t s = dsched_port_irq_off();
        dsched_port_lock();
        g_shared++;
        dsched_port_unlock();
        dsched_port_irq_restore(s);
        if ((i & 0xFFu) == 0u) {
            image_beat(0u);
            image_poll();
        }
    }
    bool done = wait_above(&g_answer, 0u);
    verdict("S32C1I contention", done && g_shared == 2u * LOCK_ROUNDS, "counted %u of %u", (unsigned)g_shared,
            2u * LOCK_ROUNDS);

    image_doing("masked wait");
    verdict("WAITI with an interrupt already pending", masked_wait() == 1u && ask(4u) == 1u, "");

    image_doing("first use of a coprocessor");
    uint32_t f0 = first_use(), f1 = ask(5u);
    verdict("coprocessors start at their first use", f0 == 1u && f1 == 1u, "%x %x", (unsigned)f0, (unsigned)f1);

    image_doing("alloca");
    uint32_t a0 = alloca_chain(24u), a1 = ask(6u);
    verdict("alloca with the caller in memory", a0 == 300u && a1 == 300u, "%u %u", (unsigned)a0, (unsigned)a1);
    image_doing("syscall");
    const uint32_t y0 = syscall_chain(24u), y1 = syscall_chain(2u);
    verdict("syscall 0 leaves no caller in the registers", y0 == 300u && y1 == 3u, "%u %u", (unsigned)y0, (unsigned)y1);

    /* What a flash write does to a kernel is the normal state here. */
    uint32_t icache = R(EXTMEM_ICACHE_CTRL_REG), dcache = R(EXTMEM_DCACHE_CTRL_REG);
    verdict("flash caches off", (icache & EXTMEM_ICACHE_ENABLE) == 0u && (dcache & EXTMEM_DCACHE_ENABLE) == 0u,
            "ICACHE %08x DCACHE %08x", (unsigned)icache, (unsigned)dcache);
}

void image_main(void)
{
    __asm__ volatile("rsil a2, 0" : : : "a2");
    image_start_core1();
    run_checks();
    image_printf("bringup %s\r\n", g_failed == 0 ? "PASSED" : "FAILED");
    image_finished();
    for (;;) {
        image_beat(0u);
        image_poll();
    }
}

/* The stand-in core names the suite's entry points; no task of it runs here. */
void contract_run(unsigned core) { (void)core; dsched_port_panic("contract_run"); }
void contract_partner_loop(unsigned core) { (void)core; dsched_port_panic("contract_partner_loop"); }
