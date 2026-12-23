/*
 * MAIN-FIX-02 E2 — the CDC TX policy (src/drivers/usb/cdc_tx.c), compiled as
 * shipped over a fake FIFO, a fake clock and a fake DTR.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "cdc_tx.h"
#include "tassert.h"

#define YIELD_MS 10u

typedef struct {
    size_t   fifo_cap;
    size_t   level;
    size_t   max_per_call;       /* the FIFO takes at most this per queue call */
    bool     drains_between;     /* the host empties the FIFO after each queue */
    bool     dtr;
    uint32_t clock;
    bool     held;
    bool     reentered;
    int      yields, yields_outside_section;
    int      sections, open_sections, progress;
    int      flushes;
    uint8_t  sink[4096];
    size_t   sunk;
    /* called from yield: lets a test act as another writer while a write waits */
    void   (*on_yield)(void *);
    const duneos_cdc_tx_ops_t *ops;
} fake_t;

static bool f_lock(void *c, uint32_t timeout_ms)
{
    fake_t *f = c;
    (void)timeout_ms;
    if (f->held) return false;
    f->held = true;
    return true;
}

static void f_unlock(void *c) { ((fake_t *)c)->held = false; }

static size_t f_queue(void *c, const uint8_t *p, size_t n)
{
    fake_t *f = c;
    size_t room = f->fifo_cap - f->level;
    size_t take = n < room ? n : room;
    if (take > f->max_per_call) take = f->max_per_call;
    memcpy(f->sink + f->sunk, p, take);
    f->sunk += take;
    f->level += take;
    if (f->drains_between) f->level = 0;
    return take;
}

static size_t f_space(void *c)
{
    fake_t *f = c;
    return f->fifo_cap - f->level;
}

static void f_flush(void *c) { ((fake_t *)c)->flushes++; }
static bool f_dtr(void *c) { return ((fake_t *)c)->dtr; }
static uint32_t f_now(void *c) { return ((fake_t *)c)->clock; }

static void f_yield(void *c)
{
    fake_t *f = c;
    f->yields++;
    if (f->open_sections == 0) f->yields_outside_section++;
    f->clock += YIELD_MS;
    if (f->on_yield) f->on_yield(f);
}

static int f_enter(void *c)
{
    fake_t *f = c;
    f->sections++;
    f->open_sections++;
    return f->sections;
}

static void f_progress(void *c, int tok) { (void)tok; ((fake_t *)c)->progress++; }
static void f_leave(void *c, int tok) { (void)tok; ((fake_t *)c)->open_sections--; }

static const duneos_cdc_tx_ops_t OPS = {
    .lock = f_lock, .unlock = f_unlock, .queue = f_queue, .space = f_space, .flush = f_flush,
    .dtr = f_dtr, .now_ms = f_now, .yield = f_yield,
    .section_enter = f_enter, .section_progress = f_progress,
    .section_leave = f_leave,
};

static fake_t fresh(void)
{
    fake_t f;
    memset(&f, 0, sizeof(f));
    f.fifo_cap = 512;
    f.max_per_call = 512;
    f.dtr = true;
    f.ops = &OPS;
    return f;
}

static void pattern(uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) p[i] = (uint8_t)(i * 7 + 3);
}

static void test_a_write_larger_than_the_fifo_is_queued_in_full_and_in_order(void)
{
    fake_t f = fresh();
    uint8_t in[2000];
    pattern(in, sizeof(in));
    f.max_per_call = 7;
    f.drains_between = true;

    duneos_cdc_tx_write(&OPS, &f, in, sizeof(in));

    CHECK_INT(f.sunk, sizeof(in));
    CHECK(memcmp(f.sink, in, sizeof(in)) == 0);
    CHECK_INT(f.sections, 1);
    CHECK_INT(f.open_sections, 0);
    CHECK(f.progress > 0);
    CHECK(!f.held);
}

static void host_drains(void *c) { ((fake_t *)c)->level = 0; }

static void test_progress_restarts_the_stall_clock(void)
{
    fake_t f = fresh();
    uint8_t in[1500];
    pattern(in, sizeof(in));
    f.fifo_cap = 20;
    f.on_yield = host_drains;

    duneos_cdc_tx_write(&OPS, &f, in, sizeof(in));

    CHECK_INT(f.sunk, sizeof(in));
    CHECK(memcmp(f.sink, in, sizeof(in)) == 0);
    CHECK(f.clock > CDC_SEND_STALL_MS);
    CHECK_INT(f.yields_outside_section, 0);
}

static void test_without_a_terminal_the_write_does_not_wait(void)
{
    fake_t f = fresh();
    uint8_t in[2000];
    pattern(in, sizeof(in));
    f.dtr = false;

    duneos_cdc_tx_write(&OPS, &f, in, sizeof(in));

    CHECK_INT(f.yields, 0);
    CHECK_INT(f.clock, 0);
    CHECK_INT(f.sunk, 512);
    CHECK_INT(f.open_sections, 0);
}

static void test_a_fifo_that_never_drains_ends_at_the_stall_bound(void)
{
    fake_t f = fresh();
    uint8_t in[2000];
    pattern(in, sizeof(in));

    duneos_cdc_tx_write(&OPS, &f, in, sizeof(in));

    CHECK_INT(f.sunk, 512);
    CHECK(f.yields > 0);
    CHECK_INT(f.yields_outside_section, 0);
    CHECK(f.clock >= CDC_SEND_STALL_MS);
    CHECK(f.clock < CDC_SEND_STALL_MS + 2 * YIELD_MS);
    CHECK_INT(f.open_sections, 0);
    CHECK(!f.held);
}

static void test_the_stall_bound_is_below_a_second(void)
{
    CHECK(CDC_SEND_STALL_MS < 1000u);
    CHECK(CDC_SEND_LOG_STALL_MS < CDC_SEND_STALL_MS);
}

static bool contains(const uint8_t *hay, size_t n, const char *needle)
{
    size_t m = strlen(needle);
    for (size_t i = 0; i + m <= n; i++)
        if (memcmp(hay + i, needle, m) == 0) return true;
    return false;
}

typedef struct { fake_t *f; int log_taken; } log_probe_t;
static log_probe_t s_probe;

static void log_while_waiting(void *c)
{
    fake_t *f = c;
    size_t before = f->sunk;
    duneos_cdc_tx_log(&OPS, f, "LOGLINE\n", 8);
    if (f->sunk != before) s_probe.log_taken++;
}

static void test_a_log_line_never_lands_inside_a_shell_write(void)
{
    fake_t f = fresh();
    uint8_t in[800];
    pattern(in, sizeof(in));
    s_probe.f = &f;
    s_probe.log_taken = 0;
    f.on_yield = log_while_waiting;

    duneos_cdc_tx_write(&OPS, &f, in, sizeof(in));

    CHECK_INT(s_probe.log_taken, 0);
    CHECK_INT(f.sunk, 512);
    CHECK(memcmp(f.sink, in, 512) == 0);
    CHECK(!contains(f.sink, f.sunk, "LOGLINE"));
}

static void test_a_log_line_goes_out_whole_when_the_console_is_idle(void)
{
    fake_t f = fresh();

    duneos_cdc_tx_log(&OPS, &f, "LOGLINE\n", 8);

    CHECK_INT(f.sunk, 8);
    CHECK(memcmp(f.sink, "LOGLINE\n", 8) == 0);
    CHECK(!f.held);
}

static void test_a_log_line_gives_up_on_a_full_fifo_after_its_own_bound(void)
{
    fake_t f = fresh();
    f.level = f.fifo_cap;

    duneos_cdc_tx_log(&OPS, &f, "LOGLINE\n", 8);

    CHECK_INT(f.sunk, 0);
    CHECK(f.clock >= CDC_SEND_LOG_STALL_MS);
    CHECK(f.clock < CDC_SEND_LOG_STALL_MS + 2 * YIELD_MS);
    CHECK(!f.held);
}

static void test_a_log_line_is_dropped_when_the_lock_is_not_free(void)
{
    fake_t f = fresh();
    f.held = true;

    duneos_cdc_tx_log(&OPS, &f, "LOGLINE\n", 8);

    CHECK_INT(f.sunk, 0);
    CHECK(f.held);
}

static void test_a_log_line_that_does_not_fit_leaves_no_fragment(void)
{
    fake_t f = fresh();
    f.level = f.fifo_cap - 5;

    duneos_cdc_tx_log(&OPS, &f, "LOGLINE\n", 8);

    CHECK_INT(f.sunk, 0);
    CHECK(!f.held);
    CHECK_INT(f.open_sections, 0);
}

static void host_drains_all(void *c) { ((fake_t *)c)->level = 0; }

static void test_a_log_line_waits_for_room_then_goes_out_whole(void)
{
    fake_t f = fresh();
    f.level = f.fifo_cap - 5;
    f.on_yield = host_drains_all;

    duneos_cdc_tx_log(&OPS, &f, "LOGLINE\n", 8);

    CHECK_INT(f.sunk, 8);
    CHECK(memcmp(f.sink, "LOGLINE\n", 8) == 0);
    CHECK_INT(f.open_sections, 0);
}

int main(void)
{
    test_a_log_line_that_does_not_fit_leaves_no_fragment();
    test_a_log_line_waits_for_room_then_goes_out_whole();
    test_a_write_larger_than_the_fifo_is_queued_in_full_and_in_order();
    test_progress_restarts_the_stall_clock();
    test_without_a_terminal_the_write_does_not_wait();
    test_a_fifo_that_never_drains_ends_at_the_stall_bound();
    test_the_stall_bound_is_below_a_second();
    test_a_log_line_never_lands_inside_a_shell_write();
    test_a_log_line_goes_out_whole_when_the_console_is_idle();
    test_a_log_line_gives_up_on_a_full_fifo_after_its_own_bound();
    test_a_log_line_is_dropped_when_the_lock_is_not_free();
    return t_report("test_cdc_tx");
}
