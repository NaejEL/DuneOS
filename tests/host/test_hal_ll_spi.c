/*
 * The SPI transfer engine of hal_spi.c (ll_spi_xfer.h), the shipped text, against a fake of the
 * controller (fake_spi/). Whatever the length, the alignment and the place of the buffers, the
 * wire sees the caller's bytes once and in order, the caller gets the device's, nothing beside
 * the receive buffer is touched, and the DMA is only given what it can take.
 */
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ll_spi_xfer.h"
#include "tassert.h"

spi_dev_t hw;
static ll_spi_t x;
static uint64_t now_us;
static int hang_at, starts, waits, bounces, late;
static bool no_bounce;
static uint8_t wire[70000];
static size_t wired;

/* Two memories: the DMA reaches the first only. */
static _Alignas(8) uint8_t near[2][20032], far[2][20032], bounce_mem[LL_SPI_BOUNCE];

void fake_viol(const char *what) { t_run++; t_fail++; fprintf(stderr, "  VIOLATION %s\n", what); }
static bool within(const void *p, size_t n, const void *a, size_t size)
{
    return (const uint8_t *)p >= (const uint8_t *)a && (const uint8_t *)p + n <= (const uint8_t *)a + size;
}
bool fake_dma_reaches(const void *p, size_t n)
{
    return within(p, n, near, sizeof near) || within(p, n, bounce_mem, sizeof bounce_mem);
}
static uint8_t answer(size_t i, uint8_t out) { return (uint8_t)(out ^ (i * 31 + 7)); }
uint8_t fake_wire(uint8_t out)
{
    uint8_t in = answer(wired, out);
    wire[wired++] = out;
    return in;
}
bool fake_hang(void) { return ++starts == hang_at; }
const lldesc_t *fake_desc_at(uint32_t a)
{
    return a == (uint32_t)(uintptr_t)x.tx ? x.tx : a == (uint32_t)(uintptr_t)x.rx ? x.rx : NULL;
}

static int env_wait(void *ctx, uint32_t ms)
{
    (void)ctx;
    waits++;
    if (hw.looks) hw.done = true;
    if (hw.done && !late) {
        hw.looks = 0;
        if (!hw.int_en) fake_viol("a wait with the interrupt off");
        if (!ll_spi_isr(&x)) fake_viol("the handler did not see the end");
        if (hw.int_en) fake_viol("the interrupt left on");
        return 1;
    }
    now_us += (uint64_t)ms * 1000u;
    return 0;
}
static uint64_t env_now(void) { return now_us += 3; }
static void env_reset(void *ctx)
{
    (void)ctx;
    int r = hw.resets;
    bool selected = hw.dma_selected;     /* not a register of the controller */
    memset(&hw, 0, sizeof hw);
    hw.resets = r + 1;
    hw.dma_selected = selected;
}
static uint8_t *env_bounce(void *ctx) { (void)ctx; bounces++; return no_bounce ? NULL : bounce_mem; }

#ifndef FAKE_S3
static void env_dma_select(void *ctx, bool on)
{
    (void)ctx;
    if (on == hw.dma_selected) fake_viol("the DMA channel selected or freed twice");
    hw.dma_selected = on;
}
#endif

static const ll_spi_env_t env = {
    env_wait, env_now, env_reset, fake_dma_reaches, env_bounce,
#ifndef FAKE_S3
    env_dma_select,
#endif
};
static const ll_spi_dev_t fast = { .clock = 11, .hz = 40000000, .mode = 0, .miso_delay = 2 };
static const ll_spi_dev_t slow = { .clock = 22, .hz = 400000, .mode = 3 };

static void fresh(const ll_spi_dev_t *d)
{
    memset(&hw, 0, sizeof hw);
    memset(&x, 0, sizeof x);
    x.hw = &hw;
    x.env = &env;
    x.dma_tx = 2;
    x.dma_rx = 3;
    hang_at = -1;
    starts = waits = bounces = late = 0;
    no_bounce = false;
    wired = 0;
    ll_spi_hw_setup(&x);
    ll_spi_use(&x, d);
}

static void one(uint8_t *tx, uint8_t *rx, size_t n)
{
    static uint8_t sent[20032];
    const uint8_t guard = 0xC3;
    if (tx) for (size_t i = 0; i < n; i++) tx[i] = (uint8_t)(i * 17 + n);
    if (rx) { rx[-1] = guard; rx[n] = guard; rx[n + 1] = guard; rx[n + 2] = guard; }
    if (tx) memcpy(sent, tx, n); else memset(sent, 0, n);
    wired = 0;
    CHECK_INT(ll_spi_xfer(&x, tx, rx, n), 0);
    CHECK_INT(wired, n);
    if (tx) CHECK(memcmp(wire, sent, n) == 0);
    if (rx) {
        bool ok = rx[-1] == guard && rx[n] == guard && rx[n + 1] == guard && rx[n + 2] == guard;
        for (size_t i = 0; ok && i < n; i++) ok = rx[i] == answer(i, sent[i]);
        CHECK(ok);
    }
    CHECK(!hw.int_en);
}

static void test_every_shape(void)
{
    static const size_t len[] = { 1, 2, 3, 4, 5, 63, 64, 65, 66, 67, 68, 100, 511, 512, 513, 516, 1027,
                                  4091, 4092, 4093, 4096, 8183, 8184, 8185, 12345, 20000 };
    for (int f = 0; f < 2; f++) {
        fresh(f ? &fast : &slow);
        for (size_t l = 0; l < sizeof len / sizeof len[0]; l++)
            for (int ta = 0; ta < 4; ta++)
                for (int ra = 0; ra < 4; ra++)
                    for (int place = 0; place < 4; place++) {
                        uint8_t *tx = (place & 1 ? far[0] : near[0]) + 8 + ta;
                        uint8_t *rx = (place & 2 ? far[1] : near[1]) + 8 + ra;
                        one(tx, rx, len[l]);
                        if (ra == 0) one(tx, NULL, len[l]);
                        if (ta == 0) one(NULL, rx, len[l]);
                        if (ta == ra) one(rx, rx, len[l]);     /* the same buffer both ways */
                    }
    }
}

static void test_what_goes_where(void)
{
    fresh(&fast);
    one(near[0] + 8, NULL, 4096);                  /* a line of pixels: one start, no copy */
    CHECK_INT(starts, 1);
    CHECK_INT(bounces, 0);
    CHECK(waits > 0);
    fresh(&fast);
    one(near[0] + 8, near[1] + 8, 16);             /* a short one: polled */
    CHECK_INT(starts, 1);
    CHECK_INT(waits, 0);
    fresh(&slow);
    one(near[0] + 8, near[1] + 8, 16);             /* 320 us at 400 kHz: asleep */
    CHECK(waits > 0);
    fresh(&fast);
    one(far[0] + 8, NULL, 1024);
    CHECK_INT(bounces, 2);
    fresh(&fast);
    no_bounce = true;
    one(far[0] + 8, far[1] + 9, 1000);             /* no memory for the copy: slower, not refused */
    CHECK_INT(starts, 16);
}

/* A transfer that never ends is an error in bounded time, and the next one works. */
static void test_hang(void)
{
    static const size_t len[] = { 8, 64, 512, 4096 };
    for (int f = 0; f < 2; f++)
        for (size_t l = 0; l < 4; l++) {
            const ll_spi_dev_t *d = f ? &fast : &slow;
            fresh(d);
            hang_at = 1;
            uint64_t t0 = now_us;
            CHECK_INT(ll_spi_xfer(&x, near[0] + 8, near[1] + 8, len[l]), -ETIMEDOUT);
            CHECK(now_us - t0 < 1000000);
            CHECK_INT(hw.resets, 1);
            CHECK(x.cur == NULL);
            ll_spi_use(&x, d);
            CHECK_INT(hw.applied_clock, d->clock);
            one(near[0] + 8, near[1] + 8, len[l]);
        }
    /* The interrupt came too late for the wait, not for the transfer. */
    fresh(&slow);
    late = 1;
    one(near[0] + 8, near[1] + 8, 512);
    CHECK_INT(hw.resets, 0);
}

static void test_devices(void)
{
    fresh(&fast);
    CHECK_INT(hw.applied_mode, 0);
    CHECK_INT(hw.miso_delay, 2);
    ll_spi_use(&x, &slow);
    CHECK_INT(hw.applied_clock, 22);
    CHECK_INT(hw.applied_mode, 3);
    CHECK_INT(hw.miso_delay, 0);
    one(near[0] + 8, near[1] + 8, 512);
    ll_spi_use(&x, &fast);
    CHECK_INT(hw.applied_clock, 11);
    one(near[0] + 8, near[1] + 8, 512);
}

int main(void)
{
    test_every_shape();
    test_what_goes_where();
    test_hang();
    test_devices();
    return t_report("test_hal_ll_spi");
}
