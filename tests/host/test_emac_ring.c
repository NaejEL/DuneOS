/*
 * The EMAC's descriptor rings (arch/xtensa_esp32/hal/ll_emac_ring.h, as shipped) against a model of
 * the DMA written from the ESP32 technical reference manual, section 24.8: it follows the ring by the
 * addresses in the descriptors, fills or reads one buffer after the other, and closes a descriptor by
 * clearing its OWN bit.
 */
#include <stdlib.h>
#include <string.h>

#include "ll_emac_ring.h"
#include "tassert.h"

#define N    32
#define FULL_FIT  5      /* full frames in the ring, and the short ones that fit beside them */
#define SHORT_FIT 2
#define SIZE 256
#define FULL 1514
#define MIN  60

static emac_desc_t s_desc[N];
static uint8_t     s_buf[N * SIZE];
static emac_ring_t s_r;
static uint32_t    s_dma;        /* the address of the descriptor the DMA is at */

static void fresh(bool rx)
{
    memset(s_desc, 0xa5, sizeof(s_desc));
    memset(s_buf, 0, sizeof(s_buf));
    s_r = (emac_ring_t){ .desc = s_desc, .buf = s_buf, .count = N, .size = SIZE, .at = 3 };
    emac_ring_reset(&s_r, rx);
    s_dma = emac_dma_addr(s_desc);
}

static emac_desc_t *at(uint32_t addr)
{
    for (int i = 0; i < N; i++)
        if (emac_dma_addr(&s_desc[i]) == addr) return &s_desc[i];
    abort();
}

static uint8_t *bytes(uint32_t addr)
{
    return s_buf + (uint32_t)(addr - emac_dma_addr(s_buf));
}

/* One frame from the wire. False: missed, the DMA owns no descriptor. `stop_after` descriptors
 * leaves it unfinished (0: whole). */
static bool dma_receive(const uint8_t *frame, size_t len, uint32_t error, int stop_after)
{
    uint8_t wire[2048];
    memcpy(wire, frame, len);
    memset(wire + len, 0xFC, FCS_LEN);
    const size_t total = len + FCS_LEN;
    emac_desc_t *d = at(s_dma);
    if (!(d->status & DES0_OWN)) return false;
    for (size_t off = 0;;) {
        CHECK(d->ctrl & RDES1_RCH);
        const size_t room = d->ctrl & 0x1fff, part = total - off < room ? total - off : room;
        memcpy(bytes(d->buf), wire + off, part);
        const uint32_t first = off == 0 ? RDES0_FS : 0;
        off += part;
        emac_desc_t *next = at(d->next);
        s_dma = d->next;
        if (off == total) {
            d->status = first | RDES0_LS | (uint32_t)total << 16 | error;
            return true;
        }
        if (!(next->status & DES0_OWN)) {     /* descriptor error: truncated */
            d->status = first | RDES0_LS | RDES0_ES | 0x4000 | (uint32_t)off << 16;
            return true;
        }
        d->status = first;
        if (stop_after && --stop_after == 0) return true;
        d = next;
    }
}

static void pattern(uint8_t *f, size_t len, unsigned seed)
{
    for (size_t i = 0; i < len; i++) f[i] = (uint8_t)(seed * 31u + i * 7u + (i >> 8));
}

static bool take(const uint8_t *want, size_t len)
{
    emac_frame_t f;
    if (emac_rx_frame(&s_r, &f) != 1) return false;
    const bool same = f.head_len + f.tail_len == len && memcmp(f.head, want, f.head_len) == 0 &&
                      memcmp(f.tail, want + f.head_len, f.tail_len) == 0;
    emac_rx_release(&s_r, f.descs);
    return same;
}

static void test_frames_of_every_length_come_out_whole_and_in_order(void)
{
    fresh(true);
    srand(1);
    uint8_t  f[FULL];
    unsigned sent = 0, taken = 0, split = 0;
    size_t   lens[64];
    for (int step = 0; step < 20000; step++) {
        const size_t len = MIN + (size_t)rand() % (FULL - MIN + 1);
        if (rand() % 2 && sent - taken < 2) {      /* two whole frames always fit */
            pattern(f, len, sent);
            CHECK(dma_receive(f, len, 0, 0));
            lens[sent++ % 64] = len;
        } else if (taken < sent) {
            emac_frame_t peek;
            CHECK_INT(emac_rx_frame(&s_r, &peek), 1);
            split += peek.tail_len != 0;
            pattern(f, lens[taken % 64], taken);
            CHECK(take(f, lens[taken % 64]));
            taken++;
        }
    }
    CHECK(sent > 5000);
    CHECK(split > 500);
}

static unsigned burst(size_t len)
{
    uint8_t f[FULL];
    unsigned n = 0;
    pattern(f, len, 9);
    while (n < 2 * N && dma_receive(f, len, 0, 0)) {
        n++;
        if (at(s_dma)->status & DES0_OWN) continue;
        break;
    }
    /* The frame that met the end of the ring is truncated and dropped, not counted. */
    unsigned good = 0;
    emac_frame_t g;
    int r;
    while ((r = emac_rx_frame(&s_r, &g)) != 0) {
        if (r < 0) continue;
        CHECK_INT(g.head_len + g.tail_len, len);
        good++;
        emac_rx_release(&s_r, g.descs);
    }
    return good;
}

static void test_the_burst_the_ring_holds_with_nobody_reading(void)
{
    fresh(true);
    CHECK_INT(burst(MIN), N);
    CHECK_INT(burst(FULL), FULL_FIT);
    CHECK_INT(burst(FULL), FULL_FIT);     /* and again from the middle of the ring */

    uint8_t f[FULL];
    fresh(true);
    pattern(f, FULL, 3);
    for (int i = 0; i < FULL_FIT; i++) CHECK(dma_receive(f, FULL, 0, 0));
    for (int i = 0; i < SHORT_FIT; i++) CHECK(dma_receive(f, MIN, 0, 0));
    CHECK(!dma_receive(f, MIN, 0, 0));
    for (int i = 0; i < FULL_FIT; i++) CHECK(take(f, FULL));
    for (int i = 0; i < SHORT_FIT; i++) CHECK(take(f, MIN));
    CHECK(dma_receive(f, FULL, 0, 0));
    CHECK(take(f, FULL));
}

static void test_a_damaged_frame_is_dropped_and_the_next_one_read(void)
{
    uint8_t f[FULL];
    emac_frame_t g;
    fresh(true);
    pattern(f, FULL, 5);
    CHECK(dma_receive(f, 700, RDES0_ES | 2, 0));
    CHECK(dma_receive(f, 300, 0, 0));
    CHECK_INT(emac_rx_frame(&s_r, &g), -1);
    CHECK(take(f, 300));
    CHECK_INT(emac_rx_frame(&s_r, &g), 0);
    for (int i = 0; i < N; i++) CHECK(s_desc[i].status == DES0_OWN);
}

static void test_a_frame_still_arriving_is_left_alone(void)
{
    uint8_t f[FULL];
    emac_frame_t g;
    fresh(true);
    pattern(f, FULL, 6);
    CHECK(dma_receive(f, FULL, 0, 3));
    CHECK_INT(emac_rx_frame(&s_r, &g), 0);
    CHECK_INT(s_r.at, 0);
    CHECK(!(s_desc[0].status & DES0_OWN));

    /* It never ends and another one follows: the pieces go back, the new one is read. */
    CHECK(dma_receive(f, 100, 0, 0));
    CHECK_INT(emac_rx_frame(&s_r, &g), -1);
    CHECK(take(f, 100));
    CHECK_INT(emac_rx_frame(&s_r, &g), 0);
}

/* The DMA's transmit side: false when it owns nothing. */
static bool dma_transmit(uint8_t *out, size_t *len)
{
    emac_desc_t *d = at(s_dma);
    if (!(d->status & DES0_OWN)) return false;
    CHECK(d->status & TDES0_FS);
    *len = 0;
    for (;;) {
        CHECK(d->status & DES0_OWN);
        CHECK(d->status & TDES0_TCH);
        const size_t part = d->ctrl & 0x1fff;
        CHECK(part > 0 && part <= SIZE);
        memcpy(out + *len, bytes(d->buf), part);
        *len += part;
        const bool last = d->status & TDES0_LS;
        d->status &= ~DES0_OWN;
        s_dma = d->next;
        if (last) return true;
        d = at(s_dma);
        CHECK(!(d->status & TDES0_FS));
    }
}

static void test_transmitted_frames_reach_the_wire_whole(void)
{
    fresh(false);
    srand(2);
    uint8_t  f[FULL], got[2048];
    size_t   lens[64], len;
    unsigned sent = 0, out = 0, full = 0;
    for (int step = 0; step < 20000; step++) {
        if (rand() % 3) {
            len = 14 + (size_t)rand() % (FULL - 13);
            pattern(f, len, sent);
            const uint16_t before = s_r.at;
            if (emac_tx_frame(&s_r, f, len)) {
                lens[sent++ % 64] = len;
            } else {
                full++;
                CHECK_INT(s_r.at, before);
            }
        } else if (dma_transmit(got, &len)) {
            CHECK_INT(len, lens[out % 64]);
            pattern(f, len, out);
            CHECK(memcmp(got, f, len) == 0);
            out++;
        }
    }
    CHECK(out > 3000);
    CHECK(full > 100);
}

static void test_a_full_transmit_ring_refuses_and_a_bad_length_too(void)
{
    uint8_t f[N * SIZE + 1];
    memset(f, 1, sizeof(f));
    fresh(false);
    for (int i = 0; i < FULL_FIT; i++) CHECK(emac_tx_frame(&s_r, f, FULL));
    CHECK(!emac_tx_frame(&s_r, f, FULL));
    for (int i = 0; i < SHORT_FIT; i++) CHECK(emac_tx_frame(&s_r, f, MIN));
    CHECK(!emac_tx_frame(&s_r, f, MIN));
    fresh(false);
    CHECK(!emac_tx_frame(&s_r, f, 0));
    CHECK(!emac_tx_frame(&s_r, f, sizeof(f)));
    CHECK(emac_tx_frame(&s_r, f, SIZE));
    CHECK_INT(s_r.at, 1);
}

int main(void)
{
    test_frames_of_every_length_come_out_whole_and_in_order();
    test_the_burst_the_ring_holds_with_nobody_reading();
    test_a_damaged_frame_is_dropped_and_the_next_one_read();
    test_a_frame_still_arriving_is_left_alone();
    test_transmitted_frames_reach_the_wire_whole();
    test_a_full_transmit_ring_refuses_and_a_bad_length_too();
    return t_report("test_emac_ring");
}
