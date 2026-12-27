/*
 * contract_suite.c — the port-contract suite (SPEC-SCHED-02 AC11). Each test states a rule of dsched_port.h
 * or of the port table of the spec; the comment above it names the fault it is there to catch. Every core
 * runs every test, in step: a barrier ends each one.
 */
#include <stdatomic.h>
#include <stddef.h>

#include "contract.h"

#define NC DSCHED_NUM_CORES

static _Atomic uint32_t g_fails;
static _Atomic uint32_t g_checks;

static void put_dec(uint64_t v)
{
    char b[24];
    unsigned n = 0;
    do {
        b[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    } while (v != 0u);
    char o[24];
    for (unsigned i = 0; i < n; i++) {
        o[i] = b[n - 1u - i];
    }
    o[n] = 0;
    contract_puts(o);
}

static void fail(unsigned core, unsigned line, const char *expr)
{
    atomic_fetch_add(&g_fails, 1u);
    contract_puts("FAIL core ");
    put_dec(core);
    contract_puts(" line ");
    put_dec(line);
    contract_puts(": ");
    contract_puts(expr);
    contract_puts("\n");
}

#define CHECK(c, cond) \
    do { atomic_fetch_add(&g_checks, 1u); if (!(cond)) { fail((c), __LINE__, #cond); } } while (0)

static void relax(void)
{
    __asm__ volatile("" ::: "memory");
    contract_beat();
}

static void spin_us(uint64_t us)
{
    uint64_t end = dsched_port_now_us() + us;
    while (dsched_port_now_us() < end) {
        relax();
    }
}

/* A hang is a failure: the core that is not stuck says so. */
#define HANG_US contract_hang_us

static const char *volatile g_current_test = "?";

static void barrier(unsigned core)
{
    static _Atomic uint32_t count;
    static _Atomic uint32_t gen;
    uint32_t g = atomic_load(&gen);
    if (atomic_fetch_add(&count, 1u) + 1u == NC) {
        atomic_store(&count, 0u);
        atomic_store(&gen, g + 1u);
        return;
    }
    uint64_t start = contract_wall_us();
    while (atomic_load(&gen) == g) {
        relax();
        if (contract_wall_us() - start > HANG_US) {
            contract_puts("FAIL: the other core hangs (waiting at a barrier in ");
            contract_puts(g_current_test);
            contract_puts(")\n");
            contract_hang_dump();
            contract_exit(3);
        }
    }
    (void)core;
}

/* --- Switch ------------------------------------------------------------------------------------------ */

/* Port rule "Masking": a switch asked while masked happens inside the call that unmasks, the outermost one.
 * Fault: unmasking without ISB (the switch comes late); a request dropped while masked. */
static void t_switch_masked(unsigned c)
{
    for (unsigned round = 0; round < 200; round++) {
        uint32_t b = contract_switches_from_main[c];
        dsched_irq_t s1 = dsched_port_irq_off();
        dsched_irq_t s2 = dsched_port_irq_off();
        dsched_port_switch_request();
        CHECK(c, contract_switches_from_main[c] == b);
        dsched_port_irq_restore(s2);
        spin_us(round % 7u);
        CHECK(c, contract_switches_from_main[c] == b);
        dsched_port_irq_restore(s1);
        CHECK(c, contract_switches_from_main[c] == b + 1u);
    }
}

/* Several requests before the switch are one switch. Fault: a counter instead of a flag. */
static void t_switch_merge(unsigned c)
{
    for (unsigned round = 0; round < 200; round++) {
        uint32_t b = contract_switches_from_main[c];
        dsched_irq_t s = dsched_port_irq_off();
        for (unsigned i = 0; i < 1u + round % 5u + 1u; i++) {
            dsched_port_switch_request();
        }
        dsched_port_irq_restore(s);
        CHECK(c, contract_switches_from_main[c] == b + 1u);
    }
}

/* A request made with interrupts on switches at once, and in a task dsched_port_in_irq() is false. */
static void t_switch_unmasked(unsigned c)
{
    uint32_t b = contract_switches_from_main[c];
    CHECK(c, !dsched_port_in_irq());
    dsched_port_switch_request();
    CHECK(c, contract_switches_from_main[c] == b + 1u);
}

/* --- Directed interrupt -------------------------------------------------------------------------------- */

#if NC > 1
static _Atomic uint32_t g_ipi_sends[NC];

/* Several requests may become one call, but the last one is seen: the handler reads what the sender wrote
 * before it rang. Fault: the flag cleared after the handler (a ring during it is lost); a ring never sent. */
static void ipi_burst(unsigned c, unsigned target, unsigned n)
{
    uint32_t calls0 = contract_ipi_calls[target];
    uint32_t sends0 = atomic_load(&g_ipi_sends[target]);
    for (unsigned i = 0; i < n; i++) {
        dsched_irq_t s = dsched_port_irq_off();
        atomic_fetch_add_explicit(&contract_ipi_req[target], 1u, memory_order_release);
        atomic_fetch_add(&g_ipi_sends[target], 1u);
        dsched_port_ipi(target);
        dsched_port_irq_restore(s);
    }
    uint32_t want = atomic_load(&contract_ipi_req[target]);
    uint64_t end = dsched_port_now_us() + 200000u;
    while (contract_ipi_seen[target] != want && dsched_port_now_us() < end) {
        relax();
    }
    CHECK(c, contract_ipi_seen[target] == want);
    uint32_t calls = contract_ipi_calls[target] - calls0;
    CHECK(c, calls >= 1u);
    CHECK(c, calls <= atomic_load(&g_ipi_sends[target]) - sends0);
}

/* A core in idle_wait wakes on the ring, whether it comes before, during or after the entry. Fault: the wait
 * that tests, then sleeps (a ring between the two is lost). A lost wake is a hang, caught by the barrier. */
static _Atomic uint32_t g_idle_ready;

static void ipi_idle(unsigned c, unsigned target, unsigned delay_us)
{
    if (c == target) {
        dsched_irq_t s = dsched_port_irq_off();
        uint32_t calls0 = contract_ipi_calls[c];
        atomic_store(&g_idle_ready, 1u);
        dsched_port_idle_wait();
        dsched_port_irq_restore(s);
        CHECK(c, contract_ipi_calls[c] == calls0 + 1u);
        atomic_store(&g_idle_ready, 0u);
    } else {
        uint64_t start = contract_wall_us();
        while (atomic_load(&g_idle_ready) == 0u) {
            relax();
            if (contract_wall_us() - start > HANG_US) {
                contract_puts("FAIL: the other core hangs (ipi_idle)\n");
                contract_exit(3);
            }
        }
        spin_us(delay_us);
        dsched_irq_t s = dsched_port_irq_off();
        atomic_fetch_add_explicit(&contract_ipi_req[target], 1u, memory_order_release);
        dsched_port_ipi(target);
        dsched_port_irq_restore(s);
    }
}

static void t_ipi(unsigned c)
{
    for (unsigned round = 0; round < 40; round++) {
        unsigned sender = round & 1u;
        if (c == sender) {
            ipi_burst(c, 1u - sender, 1u + (round * 7u) % 50u);
        }
        barrier(c);
    }
    for (unsigned round = 0; round < 300; round++) {
        unsigned target = round & 1u;
        ipi_idle(c, target, (round * 13u) % 120u);
        barrier(c);
    }
    CHECK(c, 1);
}
#else
static void t_ipi(unsigned c)
{
    (void)c;
}
#endif

/* --- Timer ----------------------------------------------------------------------------------------------- */

static void wait_calls(unsigned c, uint32_t above, uint64_t us)
{
    uint64_t end = dsched_port_now_us() + us;
    while (contract_timer_calls[c] == above && dsched_port_now_us() < end) {
        relax();
    }
}

/* A deadline that has passed fires at once; UINT64_MAX disarms; a new call replaces the old one. After the
 * last deadline nothing fires again. Fault: past deadline ignored; the timer not disarmed in its handler
 * (an interrupt storm: the count runs away); arming not replacing. */
static void t_timer(unsigned c)
{
    uint32_t n = contract_timer_calls[c];
    dsched_port_timer_arm(dsched_port_now_us() - 500u);
    wait_calls(c, n, 5000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);
    CHECK(c, contract_in_irq_in_timer[c] == 1u);

    n = contract_timer_calls[c];
    dsched_port_timer_arm(0u);
    wait_calls(c, n, 5000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);

    spin_us(20000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);

    /* The deadline that is replaced is far enough for the call that sets it: under an emulator on a loaded PC, a few
     * accesses to a timer have taken more than three milliseconds. */
    n = contract_timer_calls[c];
    dsched_port_timer_arm(dsched_port_now_us() + 30000u);
    dsched_port_timer_arm(UINT64_MAX);
    spin_us(45000u);
    CHECK(c, contract_timer_calls[c] == n);

    n = contract_timer_calls[c];
    uint64_t t0 = dsched_port_now_us();
    dsched_port_timer_arm(t0 + 200000u);
    dsched_port_timer_arm(t0 + 2000u);
    wait_calls(c, n, 100000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);
    CHECK(c, contract_timer_at[c] >= t0 + 2000u);
    CHECK(c, contract_timer_at[c] < t0 + 50000u);

    n = contract_timer_calls[c];
    t0 = dsched_port_now_us();
    dsched_port_timer_arm(t0 + 20000u);
    dsched_port_timer_arm(t0 + 90000u);
    spin_us(50000u);
    CHECK(c, contract_timer_calls[c] == n);
    wait_calls(c, n, 200000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);
    CHECK(c, contract_timer_at[c] >= t0 + 90000u);

    spin_us(20000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);

    n = contract_timer_calls[c];
    dsched_irq_t s = dsched_port_irq_off();
    dsched_port_timer_arm(dsched_port_now_us() + 500u);
    spin_us(2000u);
    CHECK(c, contract_timer_calls[c] == n);
    dsched_port_irq_restore(s);
    if (!contract_timer_unmask_sync) {
        wait_calls(c, n, 100000u);
    }
    CHECK(c, contract_timer_calls[c] == n + 1u);
}

/* An interrupt that arrives just before the wait still wakes the core: the deadline falls a few µs either
 * side of the entry into idle_wait. Fault: a wait that sleeps although one is pending (a hang). */
static void t_idle_race(unsigned c)
{
    for (unsigned d = 0; d < 400; d++) {
        uint32_t n = contract_timer_calls[c];
        dsched_irq_t s = dsched_port_irq_off();
        uint64_t dl = dsched_port_now_us() + 20u + d;
        dsched_port_timer_arm(dl);
        while (dsched_port_now_us() + (d % 9u) < dl) {
            relax();
        }
        dsched_port_idle_wait();
        dsched_port_irq_restore(s);
        CHECK(c, contract_timer_calls[c] == n + 1u);
    }
}

/* --- Clock ----------------------------------------------------------------------------------------------- */

/* The published time is 64 bits: a core reads and writes it under the port's lock (the chip has no 64-bit atomics). */
static volatile uint64_t g_pub;

static uint64_t pub_get(void)
{
    dsched_irq_t s = dsched_port_irq_off();
#if NC > 1
    dsched_port_lock();
#endif
    uint64_t p = g_pub;
#if NC > 1
    dsched_port_unlock();
#endif
    dsched_port_irq_restore(s);
    return p;
}

static void pub_max(uint64_t t)
{
    dsched_irq_t s = dsched_port_irq_off();
#if NC > 1
    dsched_port_lock();
#endif
    if (g_pub < t) {
        g_pub = t;
    }
#if NC > 1
    dsched_port_unlock();
#endif
    dsched_port_irq_restore(s);
}

static void clock_loop(unsigned c, uint64_t until_us, unsigned min_reads)
{
    uint64_t last = 0;
    unsigned reads = 0;
    for (;;) {
        uint64_t p = pub_get();
        uint64_t t = dsched_port_now_us();
        CHECK(c, t >= p);
        CHECK(c, t >= last);
        last = t;
        pub_max(t);
        if (++reads >= min_reads && t >= until_us) {
            break;
        }
    }
}

/* Never goes back, on one core or between cores, across 2^32 µs; a deadline beyond 2^32 fires on time, and
 * one beyond the 32-bit alarms of the chip's timers does not fire early. Fault: a 32-bit clock or compare. */
#define CLOCK_CROSSINGS 1000u

static void t_clock(unsigned c)
{
    const uint64_t wrap = 1ull << 32;
    if (c == 0) {
        contract_clock_set(wrap - 200000u);
    }
    barrier(c);
    uint32_t n = contract_timer_calls[c];
    uint64_t t0 = dsched_port_now_us();
    uint64_t dl = t0 + 250000u;
    CHECK(c, t0 < wrap && dl > wrap);
    dsched_port_timer_arm(dl);
    clock_loop(c, wrap + 100000u, 200000u);
    CHECK(c, contract_timer_calls[c] == n + 1u);
    CHECK(c, contract_timer_at[c] >= dl);
    CHECK(c, contract_timer_at[c] < dl + 200000u);
    barrier(c);

    uint64_t far = (dsched_port_now_us() | 0xFFFFFFFFull) + 1000000u;
    dsched_port_timer_arm(far);
    n = contract_timer_calls[c];
    spin_us(15000u);
    CHECK(c, contract_timer_calls[c] == n);
    dsched_port_timer_arm(UINT64_MAX);
    barrier(c);

    /* A torn read of the two halves is a jump of 2^32 µs, and it can only happen in the few cycles around a carry:
     * the carry is crossed a thousand times, a read every few µs on each side of it. */
    if (c == 0) {
        const uint64_t first = (dsched_port_now_us() >> 32) + 1u;
        for (unsigned k = 0; k < CLOCK_CROSSINGS; k++) {
            const uint64_t edge = (first + k) << 32;
            contract_clock_set(edge - 40u);
            uint64_t last = 0;
            do {
                uint64_t t = dsched_port_now_us();
                CHECK(c, t >= last);
                CHECK(c, t + (1ull << 31) >= edge && t < edge + (1ull << 31));
                last = t;
            } while (last < edge + 40u);
        }
        contract_beat();
    }
    barrier(c);
}

/* --- Registers --------------------------------------------------------------------------------------------- */

static volatile uint32_t g_unhonoured[NC];

void contract_switch_point(void)
{
    dsched_irq_t s0 = dsched_port_irq_off();
    unsigned c = dsched_port_core_id();
    dsched_port_irq_restore(s0);
    if (contract_regs_mode[c] == 0) {
        dsched_irq_t s = dsched_port_irq_off();
        uint32_t t0 = contract_switches_total[c];
        dsched_port_switch_request();
        dsched_port_irq_restore(s);
        if (contract_switches_total[c] == t0) {
            g_unhonoured[c]++;
        }
    } else {
        spin_us(60u);
    }
}

static unsigned g_regs_bad_main[NC];
static unsigned g_regs_bad_part[NC];
static volatile uint32_t g_regs_rounds_part[NC];
static volatile int g_regs_stop[NC];

void contract_partner_loop(unsigned c)
{
    uint32_t seed = 0x5000u + c * 0x100u;
    for (;;) {
        contract_beat();
        if (g_regs_stop[c]) {
            dsched_irq_t s = dsched_port_irq_off();
            dsched_port_switch_request();
            dsched_port_irq_restore(s);
        } else {
            g_regs_bad_part[c] += contract_regs_round(seed++);
            g_regs_rounds_part[c]++;
        }
    }
}

/* Callee-saved registers survive 100,000 voluntary switches and a run of switches taken at any instruction
 * by the timer; the floating-point registers too where there are any. Fault: a register not saved or put
 * back (FPU registers, r4-r11, the order of the restore). */
static void t_regs(unsigned c)
{
    g_regs_stop[c] = 0;
    contract_regs_mode[c] = 0;
    uint32_t seed = 0x1000u + c * 0x100u;
    for (unsigned i = 0; i < 100000u; i++) {
        g_regs_bad_main[c] += contract_regs_round(seed++);
        if ((i & 255u) == 0u) {
            contract_beat();
        }
    }
    CHECK(c, g_regs_bad_main[c] == 0u);
    CHECK(c, g_regs_bad_part[c] == 0u);
    CHECK(c, g_regs_rounds_part[c] >= 90000u);
    CHECK(c, g_unhonoured[c] == 0u);

    contract_regs_mode[c] = 1;
    contract_timer_tick_mode[c] = 1;
    dsched_port_timer_arm(dsched_port_now_us() + 150u);
    uint32_t n0 = contract_switches_from_main[c];
    for (unsigned i = 0; i < 20000u; i++) {
        g_regs_bad_main[c] += contract_regs_round(seed++);
        if ((i & 255u) == 0u) {
            contract_beat();
        }
    }
    contract_timer_tick_mode[c] = 0;
    dsched_port_timer_arm(UINT64_MAX);
    contract_regs_mode[c] = 0;
    CHECK(c, g_regs_bad_main[c] == 0u);
    CHECK(c, g_regs_bad_part[c] == 0u);
    CHECK(c, contract_switches_from_main[c] - n0 >= 1000u);
    g_regs_stop[c] = 1;
}

/* --- Lock ---------------------------------------------------------------------------------------------------- */

#if NC > 1
static volatile uint32_t g_locked_counter;
static _Atomic uint32_t g_ho_held;
static _Atomic uint32_t g_ho_called;
static _Atomic uint32_t g_ho_got;
static _Atomic uint32_t g_ho_done;
static volatile uint32_t g_ho_unfair;

#define HANDOFF_ROUNDS 400u
#define HANDOFF_QUEUE_SPINS 3000u

/* Core "a" holds the lock, waits until core "b" has called for it and had time to queue, releases and asks again at
 * once: a fair lock serves b first, within one round, because delete and suspend of the core spin on this lock with
 * interrupts off. A core preempted by the host (QEMU) in that window shows as a miss, so the emulator allows a few
 * (contract_lock_handoff_misses_allowed); the chip allows none. An unfair lock misses nearly every round. */
static void handoff_rounds(unsigned c)
{
    for (uint32_t r = 1; r <= HANDOFF_ROUNDS; r++) {
        unsigned a = (r & 1u) ? 0u : 1u;
        dsched_irq_t s = dsched_port_irq_off();
        if (c == a) {
            /* The previous round's "a" still has its second lock to take: it may not find the lock held by a core that
             * waits for this round. */
            while (r > 1u && atomic_load(&g_ho_done) != r - 1u) {
            }
            dsched_port_lock();
            atomic_store(&g_ho_held, r);
            while (atomic_load(&g_ho_called) != r) {
            }
            for (volatile unsigned i = 0; i < HANDOFF_QUEUE_SPINS; i++) {
            }
            dsched_port_unlock();
            dsched_port_lock();
            if (atomic_load(&g_ho_got) != r) {
                g_ho_unfair++;
            }
            dsched_port_unlock();
            atomic_store(&g_ho_done, r);
            while (atomic_load(&g_ho_got) != r) {
            }
        } else {
            while (atomic_load(&g_ho_held) != r) {
            }
            atomic_store(&g_ho_called, r);
            dsched_port_lock();
            atomic_store(&g_ho_got, r);
            dsched_port_unlock();
        }
        dsched_port_irq_restore(s);
    }
}


/* The lock excludes and loses no increment; a core that waits is served in turn. Faults: no exclusion; a lock
 * not released with release order (the count falls short); an unfair lock, which the hand-off rounds catch where
 * the platform asks for fairness (the PC's test-and-set lock is unfair by construction). */
static void t_lock(unsigned c)
{
    barrier(c);
    for (unsigned i = 0; i < contract_lock_iters; i += 64u) {
        dsched_irq_t s = dsched_port_irq_off();
        for (unsigned j = 0; j < 64u; j++) {
            dsched_port_lock();
            g_locked_counter = g_locked_counter + 1u;
            dsched_port_unlock();
        }
        dsched_port_irq_restore(s);
    }
    barrier(c);
    CHECK(c, g_locked_counter == (uint32_t)NC * ((contract_lock_iters + 63u) / 64u * 64u));
    handoff_rounds(c);
    barrier(c);
    if (contract_lock_handoff_required) {
        CHECK(c, g_ho_unfair <= contract_lock_handoff_misses_allowed);
    }
    if (c == 0) {
        contract_puts("lock: hand-off rounds that were not served in turn: ");
        put_dec(g_ho_unfair);
        contract_puts("\n");
    }
    barrier(c);
}
#else
static void t_lock(unsigned c)
{
    (void)c;
}
#endif

/* --- Runner -------------------------------------------------------------------------------------------------------- */

typedef void (*test_fn)(unsigned);

static const struct {
    const char *name;
    test_fn     fn;
} g_tests[] = {
    { "switch_masked", t_switch_masked }, { "switch_merge", t_switch_merge },
    { "switch_unmasked", t_switch_unmasked }, { "ipi", t_ipi }, { "timer", t_timer },
    { "idle_race", t_idle_race }, { "clock", t_clock }, { "regs", t_regs }, { "lock", t_lock },
};

const unsigned contract_test_count = sizeof g_tests / sizeof g_tests[0];

void contract_run(unsigned c)
{
    for (unsigned i = 0; i < sizeof g_tests / sizeof g_tests[0]; i++) {
        barrier(c);
        uint32_t f0 = atomic_load(&g_fails);
        g_current_test = g_tests[i].name;
        contract_test_started(g_tests[i].name);
        g_tests[i].fn(c);
        barrier(c);
        if (c == 0) {
            contract_puts(atomic_load(&g_fails) == f0 ? "ok   " : "FAIL ");
            contract_puts(g_tests[i].name);
            contract_puts("\n");
        }
    }
    barrier(c);
    if (c == 0) {
        contract_puts("cores=");
        put_dec(NC);
        contract_puts(" checks=");
        put_dec(atomic_load(&g_checks));
        contract_puts(" failed=");
        put_dec(atomic_load(&g_fails));
        contract_puts("\n");
        contract_exit(atomic_load(&g_fails) == 0u ? 0 : 1);
    }
    for (;;) {
        relax();
    }
}
