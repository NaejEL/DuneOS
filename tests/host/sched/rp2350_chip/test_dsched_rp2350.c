/*
 * test_dsched_rp2350.c — arch/rp2350/sched/dsched_rp2350.c on the PC, against a model of the SIO registers
 * (SPEC-SCHED-02). The model advances MTIME by one microsecond at every register access, applies the effect of a write
 * at the next access (the code writes through the pointer it was given), and checks what the datasheet requires:
 *
 *   clock     3.1.8: a read of the two halves never tears across a carry of 2^32
 *   timer     3.1.8: the compare register never holds, for an instant, a value below both the old and the new deadline
 *             (a spurious interrupt would fire); a past deadline is taken at once; the handler tolerates an interrupt
 *             with nothing due, and disarms (all ones) before it calls the core
 *   doorbell  3.1.6: OUT_SET raises the other core's flags, the handler clears them before it calls the core, a ring
 *             made during the handler is not lost
 *   core 1    5.3: the ROM's hand-over sequence over the FIFOs, a wrong echo starts it again, a core that does not
 *             answer is an error after 100 ms, not a hang
 *
 * What a PC cannot show: the order of two stores on the real bus, the fence, the hardware's own behaviour. The model
 * is the datasheet's text, not the chip.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "duneos/dsched.h"
#include "dsched_rp2350.h"

/* The model's own copy of the datasheet's numbers (RP2350 datasheet, 3.1 and the interrupt table of 3.2): it does not
 * read the code's header, so a wrong offset or interrupt number there is a failure here. */
enum {
    LIT_FIFO_ST = 0x050, LIT_FIFO_WR = 0x054, LIT_FIFO_RD = 0x058,
    LIT_DOORBELL_OUT_SET = 0x180, LIT_DOORBELL_IN_SET = 0x188, LIT_DOORBELL_IN_CLR = 0x18C,
    LIT_MTIME_CTRL = 0x1A4, LIT_MTIME = 0x1B0, LIT_MTIMEH = 0x1B4, LIT_MTIMECMP = 0x1B8, LIT_MTIMECMPH = 0x1BC,
    LIT_FIFO_VLD = 1, LIT_FIFO_RDY = 2, LIT_MTIME_EN = 1,
    LIT_IRQ_SIO_BELL = 26, LIT_IRQ_SIO_MTIMECMP = 29,
};

unsigned fake_sio_core;
unsigned fake_irq_off_depth;
unsigned fake_fences;

static int g_failed;
static unsigned g_checks;

#define CHECK(cond) \
    do { g_checks++; if (!(cond)) { g_failed++; printf("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

/* --- The model ------------------------------------------------------------------------------------------- */

#define NREGS (0x200u / 4u)

static volatile uint32_t g_regs[NREGS];
static uint64_t g_now;
static unsigned g_last_off = 0xFFFFu;
static unsigned g_last_core;
static unsigned g_in_clr_phase;
static unsigned g_events;
static unsigned g_last_events;
static unsigned g_irq_enabled[32];
static unsigned g_fences_at_ipi_call;
static unsigned g_last_depth;
static unsigned g_last_fences;
static unsigned g_fences_at_ring;
static unsigned g_fences_at_clr_write;
static unsigned g_events_at_wr[8];
static unsigned g_wr_n;
static unsigned g_cmp_writes_unmasked;

static uint32_t g_in[2];
static uint64_t g_cmp[2] = { UINT64_MAX, UINT64_MAX };
static uint64_t g_cmp_floor;      /* the lowest value the compare register held since the tracker was reset */
static int g_track_cmp;

static uint32_t g_rx[16];
static unsigned g_rx_n;
enum { ROM_NORMAL, ROM_WRONG_ONCE, ROM_SILENT } g_rom_mode;
static unsigned g_rom_pos;
static int g_rom_wrong_done;
static int g_rom_started;
static uint32_t g_rom_got[6];
static uint32_t g_rom_seq_expect[6];

static void cmp_changed(unsigned core)
{
    if (g_track_cmp && g_cmp[core] < g_cmp_floor) {
        g_cmp_floor = g_cmp[core];
    }
}

static void rom_write(uint32_t v)
{
    if (g_rom_mode == ROM_SILENT) {
        return;
    }
    uint32_t reply = v;
    if (v == g_rom_seq_expect[g_rom_pos]) {
        g_rom_got[g_rom_pos] = v;
        g_rom_pos++;
        if (g_rom_mode == ROM_WRONG_ONCE && g_rom_pos == 3u && !g_rom_wrong_done) {
            g_rom_wrong_done = 1;
            g_rom_pos = 0u;
            reply = 0xFFFFFFFFu;
        }
        if (g_rom_pos == 6u) {
            g_rom_started = 1;
        }
    } else {
        g_rom_pos = 0u;
        reply = 0xFFFFFFFFu;
    }
    if (g_rx_n < 16u) {
        g_rx[g_rx_n++] = reply;
    }
}

static void settle(void)
{
    unsigned off = g_last_off;
    if (off == 0xFFFFu) {
        return;
    }
    uint32_t v = g_regs[off / 4u];
    unsigned c = g_last_core;
    unsigned depth = g_last_depth;
    g_last_off = 0xFFFFu;
    switch (off) {
    case LIT_FIFO_RD:
        if (g_rx_n > 0u) {
            for (unsigned i = 1; i < g_rx_n; i++) {
                g_rx[i - 1u] = g_rx[i];
            }
            g_rx_n--;
        }
        break;
    case LIT_FIFO_WR:
        if (g_wr_n < 8u) {
            g_events_at_wr[g_wr_n++] = g_last_events;
        }
        rom_write(v);
        break;
    case LIT_DOORBELL_OUT_SET:
        g_fences_at_ring = g_last_fences;
        g_in[1u - c] |= v;
        break;
    case LIT_DOORBELL_IN_SET:
        g_fences_at_ring = g_last_fences;
        g_in[c] |= v;
        break;
    case LIT_DOORBELL_IN_CLR:
        /* The handler reads the flags, then writes them back: the second access clears. */
        g_in_clr_phase ^= 1u;
        if (g_in_clr_phase == 0u) {
            g_fences_at_clr_write = g_last_fences;
            g_in[c] &= ~v;
        }
        break;
    case LIT_MTIME_CTRL:
        break;
    case LIT_MTIMECMP:
        if (g_track_cmp && depth == 0u) {
            g_cmp_writes_unmasked++;
        }
        g_cmp[c] = (g_cmp[c] & 0xFFFFFFFF00000000ull) | v;
        cmp_changed(c);
        break;
    case LIT_MTIMECMPH:
        if (g_track_cmp && depth == 0u) {
            g_cmp_writes_unmasked++;
        }
        g_cmp[c] = (g_cmp[c] & 0xFFFFFFFFull) | ((uint64_t)v << 32);
        cmp_changed(c);
        break;
    default:
        break;
    }
}

volatile uint32_t *fake_sio_reg(unsigned off)
{
    settle();
    g_now++;
    g_last_off = off;
    g_last_core = fake_sio_core;
    g_last_depth = fake_irq_off_depth;
    g_last_events = g_events;
    g_last_fences = fake_fences;
    switch (off) {
    case LIT_MTIME:
        g_regs[off / 4u] = (uint32_t)g_now;
        break;
    case LIT_MTIMEH:
        g_regs[off / 4u] = (uint32_t)(g_now >> 32);
        break;
    case LIT_FIFO_ST:
        g_regs[off / 4u] = LIT_FIFO_RDY | (g_rx_n > 0u ? LIT_FIFO_VLD : 0u);
        break;
    case LIT_FIFO_RD:
        g_regs[off / 4u] = g_rx_n > 0u ? g_rx[0] : 0u;
        break;
    case LIT_DOORBELL_IN_CLR:
        if (g_in_clr_phase == 0u) {
            g_regs[off / 4u] = g_in[fake_sio_core];
        }
        break;
    default:
        break;
    }
    return &g_regs[off / 4u];
}

static void sync(void)
{
    settle();
}

/* --- The stand-ins for what the chip half calls ---------------------------------------------------------- */

static unsigned g_timer_calls;
static unsigned g_ipi_calls;
static uint64_t g_cmp_at_timer_call;
static uint32_t g_in_at_ipi_call;
static int g_ring_in_handler;
void dsched_on_timer(void)
{
    sync();
    g_cmp_at_timer_call = g_cmp[fake_sio_core];
    g_timer_calls++;
}

void dsched_on_ipi(void)
{
    sync();
    g_in_at_ipi_call = g_in[fake_sio_core];
    g_fences_at_ipi_call = fake_fences;
    g_ipi_calls++;
    if (g_ring_in_handler) {
        g_ring_in_handler = 0;
        dsched_port_ipi(fake_sio_core);
    }
}

void dsched_arch_irq_enable(unsigned irq)
{
    if (irq < 32u) {
        g_irq_enabled[irq]++;
    }
}

void dsched_arch_send_event(void)
{
    g_events++;
}

/* --- Tests ----------------------------------------------------------------------------------------------- */

/* A thousand carries of 2^32, each crossed at a different distance from the reads: a torn read is a jump of 2^32. */
static void test_clock(void)
{
    for (unsigned k = 1; k <= 1000u; k++) {
        uint64_t edge = (uint64_t)k << 32;
        g_now = edge - 3u - (k % 7u);
        uint64_t last = 0;
        unsigned n = 0;
        do {
            uint64_t t = dsched_port_now_us();
            CHECK(t >= last);
            CHECK(last == 0u || t - last < 64u);
            last = t;
            n++;
        } while (last < edge + 8u && n < 100u);
    }
}

static void arm_checked(uint64_t old, uint64_t new)
{
    sync();
    g_cmp[0] = old;
    g_cmp_floor = old;
    g_track_cmp = 1;
    g_cmp_writes_unmasked = 0;
    dsched_port_timer_arm(new);
    sync();
    g_track_cmp = 0;
    CHECK(g_cmp_writes_unmasked == 0u);   /* with interrupts masked, or a timer interrupt could land between the halves */
    CHECK(g_cmp[0] == new);
    CHECK(g_cmp_floor >= (old < new ? old : new));
}

static void test_timer(void)
{
    fake_sio_core = 0;
    g_now = 1000000u;
    arm_checked(UINT64_MAX, 1500000u);
    arm_checked(1500000u, 1200000u);
    arm_checked(1200000u, UINT64_MAX);
    arm_checked(0x00000001FFFFFFF0ull, 0x0000000200000010ull);
    arm_checked(0x0000000200000010ull, 0x00000001FFFFFFF0ull);
    arm_checked(0x00000002FFFFFFFFull, 0x0000000300000000ull);

    /* An interrupt with nothing due (re-armed further away before it was taken) does not reach the core. */
    unsigned n = g_timer_calls;
    g_now = 1000000u;
    dsched_port_timer_arm(2000000u);
    dsched_rp2350_timer_irq();
    CHECK(g_timer_calls == n);
    dsched_port_timer_arm(UINT64_MAX);
    dsched_rp2350_timer_irq();
    CHECK(g_timer_calls == n);

    /* A deadline that has come is taken once, and the compare register is disarmed before the core is called. */
    dsched_port_timer_arm(g_now + 10u);
    g_now += 100u;
    dsched_rp2350_timer_irq();
    sync();
    CHECK(g_timer_calls == n + 1u);
    CHECK(g_cmp_at_timer_call == UINT64_MAX);
    dsched_rp2350_timer_irq();
    CHECK(g_timer_calls == n + 1u);

    /* The other core's compare register is its own. */
    fake_sio_core = 1;
    g_cmp[0] = 777u;
    dsched_port_timer_arm(5000000u);
    sync();
    CHECK(g_cmp[1] == 5000000u && g_cmp[0] == 777u);
    fake_sio_core = 0;
}

static void test_doorbell(void)
{
    fake_sio_core = 0;
    g_in[0] = g_in[1] = 0;
    unsigned fences = fake_fences;
    dsched_port_ipi(1u);
    sync();
    CHECK(g_in[1] == 1u && g_in[0] == 0u);
    CHECK(g_fences_at_ring > fences);   /* what was written before the ring is visible before the other core is interrupted */

    fake_sio_core = 1;
    unsigned n = g_ipi_calls;
    g_ring_in_handler = 1;
    dsched_rp2350_bell_irq();
    sync();
    CHECK(g_ipi_calls == n + 1u);
    CHECK(g_in_at_ipi_call == 0u);   /* the flags were cleared before the core was called */
    CHECK(g_fences_at_ipi_call > g_fences_at_clr_write);   /* and ordered before what the core then reads */
    CHECK(g_in[1] == 1u);            /* the ring made during the handler is still raised: the level answers again */

    fake_sio_core = 1;
    g_in[1] = 0;
    dsched_port_ipi(1u);              /* a core can ring itself */
    sync();
    CHECK(g_in[1] == 1u);
    fake_sio_core = 0;
}

static void rom_reset(int mode)
{
    g_rom_mode = mode;
    g_rom_pos = 0u;
    g_rom_wrong_done = 0;
    g_rom_started = 0;
    g_wr_n = 0u;
    g_rx_n = 2u;
    g_rx[0] = 0xDEAD0001u;
    g_rx[1] = 0xDEAD0002u;
    const uint32_t seq[6] = { 0u, 0u, 1u, 0x20000200u, 0x20081000u, 0x10000101u };
    for (unsigned i = 0; i < 6u; i++) {
        g_rom_seq_expect[i] = seq[i];
        g_rom_got[i] = 0xFFFFFFFFu;
    }
}

static void test_core1(void)
{
    fake_sio_core = 0;
    rom_reset(ROM_NORMAL);
    unsigned ev_start = g_events;
    CHECK(dsched_rp2350_start_core1(0x20000200u, 0x20081000u, 0x10000101u) == 0);
    sync();
    CHECK(g_rom_started);
    /* 5.3: the other core sleeps in WFE, so every write is followed by an event, and a command 0 is preceded by one more
     * (after the FIFO was drained). */
    CHECK(g_wr_n == 6u);
    CHECK(g_events_at_wr[0] - ev_start >= 1u);
    for (unsigned i = 1; i < g_wr_n; i++) {
        CHECK(g_events_at_wr[i] - g_events_at_wr[i - 1u] >= (i < 2u ? 2u : 1u));
    }
    CHECK(g_events - g_events_at_wr[5] >= 1u);
    CHECK(g_rom_got[3] == 0x20000200u && g_rom_got[4] == 0x20081000u && g_rom_got[5] == 0x10000101u);
    CHECK(g_rx_n == 0u);

    rom_reset(ROM_WRONG_ONCE);
    CHECK(dsched_rp2350_start_core1(0x20000200u, 0x20081000u, 0x10000101u) == 0);
    CHECK(g_rom_started && g_rom_wrong_done);

    rom_reset(ROM_SILENT);
    uint64_t t0 = g_now;
    CHECK(dsched_rp2350_start_core1(0x20000200u, 0x20081000u, 0x10000101u) == -1);
    CHECK(!g_rom_started);
    uint64_t waited = g_now - t0;
    /* The model counts one microsecond per register access, so 100 ms is about 100,000 accesses. */
    CHECK(waited > 90000u && waited < 400000u);
}

static void test_init_functions(void)
{
    fake_sio_core = 0;
    sync();
    g_regs[LIT_MTIME_CTRL / 4u] = 0x4u;
    dsched_rp2350_clock_init();
    sync();
    CHECK(g_regs[LIT_MTIME_CTRL / 4u] == (0x4u | LIT_MTIME_EN));   /* counting, other bits kept */

    g_cmp[0] = 1234u;
    dsched_rp2350_core_irqs();
    sync();
    CHECK(g_cmp[0] == UINT64_MAX);   /* no deadline until the core arms one */
    CHECK(g_irq_enabled[LIT_IRQ_SIO_BELL] == 1u && g_irq_enabled[LIT_IRQ_SIO_MTIMECMP] == 1u);
    unsigned others = 0;
    for (unsigned i = 0; i < 32u; i++) {
        others += g_irq_enabled[i];
    }
    CHECK(others == 2u);
}

int main(void)
{
    test_init_functions();
    test_clock();
    test_timer();
    test_doorbell();
    test_core1();
    printf("rp2350 chip half: %u checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
