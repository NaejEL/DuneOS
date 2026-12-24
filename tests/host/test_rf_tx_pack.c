/*
 * SUBGHZ-04 AC17 — mode2 words -> RMT symbols, compiled from the SHIPPED
 * kernel/duneos_kernel/src/drivers/ir/rf_tx_pack.c.
 */

#include <errno.h>
#include "duneos/rf_tx_pack.h"
#include "duneos/lirc_ioctl.h"
#include "tassert.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define SYM_D0(s) ((s) & 0x7FFFu)
#define SYM_L0(s) (((s) >> 15) & 1u)
#define SYM_D1(s) (((s) >> 16) & 0x7FFFu)
#define SYM_L1(s) (((s) >> 31) & 1u)

/* Total on-air time and the run order of a symbol array, half by half. */
static uint64_t unpack(const uint32_t *syms, size_t n, unsigned *levels, uint32_t *durs,
                       size_t *runs)
{
    uint64_t sum = 0;
    size_t r = 0;
    for (size_t i = 0; i < n; i++) {
        if (SYM_D0(syms[i])) { levels[r] = SYM_L0(syms[i]); durs[r++] = SYM_D0(syms[i]); sum += SYM_D0(syms[i]); }
        if (SYM_D1(syms[i])) { levels[r] = SYM_L1(syms[i]); durs[r++] = SYM_D1(syms[i]); sum += SYM_D1(syms[i]); }
    }
    *runs = r;
    return sum;
}

static void test_more_samples_than_one_rmt_buffer_come_out_in_order(void)
{
    enum { N = 5000 };
    uint32_t *words = malloc(N * sizeof(*words));
    uint64_t want = 0;
    for (int i = 0; i < N; i++) {
        uint32_t d = 100u + (uint32_t)(i % 97);
        words[i] = ((i % 2) == 0 ? LIRC_MODE2_PULSE : LIRC_MODE2_SPACE) | d;
        want += d;
    }
    CHECK_INT(rf_tx_total_us(words, N), want);

    rf_tx_pack_t p;
    rf_tx_pack_init(&p, words, N);
    uint32_t *syms = malloc(N * sizeof(*syms));
    size_t total = 0;
    bool done = false;
    int steps = 0;
    while (!done) {
        total += rf_tx_pack_step(&p, syms + total, 64, &done);
        steps++;
    }
    CHECK(steps > 30);
    CHECK_INT(total, N / 2);

    unsigned *lv = malloc(2 * N * sizeof(*lv));
    uint32_t *du = malloc(2 * N * sizeof(*du));
    size_t runs;
    CHECK_INT(unpack(syms, total, lv, du, &runs), want);
    CHECK_INT(runs, N);
    for (int i = 0; i < N; i++) {
        CHECK_INT(lv[i], (i % 2) == 0 ? 1 : 0);
        CHECK_INT(du[i], 100 + (i % 97));
    }
    free(words); free(syms); free(lv); free(du);
}

static void test_a_long_run_is_split_not_clamped(void)
{
    uint32_t w[] = { LIRC_MODE2_PULSE | 400, LIRC_MODE2_SPACE | 70000,
                     LIRC_MODE2_PULSE | 400, LIRC_MODE2_SPACE | 32768 };
    rf_tx_pack_t p;
    rf_tx_pack_init(&p, w, 4);
    uint32_t syms[16];
    bool done;
    size_t n = rf_tx_pack_step(&p, syms, 16, &done);
    CHECK(done);
    unsigned lv[16];
    uint32_t du[16];
    size_t runs;
    CHECK_INT(unpack(syms, n, lv, du, &runs), 400 + 70000 + 400 + 32768);
    CHECK_INT(du[1], 32767);
    CHECK_INT(du[2], 32767);
    CHECK_INT(du[3], 70000 - 2 * 32767);
    CHECK_INT(lv[1], 0);
    CHECK_INT(lv[2], 0);
    CHECK_INT(lv[3], 0);
    CHECK_INT(du[5], 32767);
    CHECK_INT(du[6], 1);
    for (size_t i = 0; i < runs; i++) CHECK(du[i] <= RF_TX_MAX_RUN_US);
}

static void test_a_50000_us_space_is_sent_in_full_as_idle(void)
{
    uint32_t w[] = { LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 50000, LIRC_MODE2_PULSE | 560 };
    rf_tx_pack_t p;
    rf_tx_pack_init(&p, w, 3);
    uint32_t syms[8];
    bool done;
    size_t n = rf_tx_pack_step(&p, syms, 8, &done);
    CHECK(done);
    unsigned lv[16];
    uint32_t du[16];
    size_t runs;
    CHECK_INT(unpack(syms, n, lv, du, &runs), 560 + 50000 + 560);
    uint32_t idle = 0;
    for (size_t i = 0; i < runs; i++) {
        if (lv[i] == 0 && du[i] != 0) idle += du[i];
    }
    CHECK_INT(idle, 50000);
    CHECK_INT(rf_tx_total_us(w, 3), 560 + 50000 + 560);
}

static void test_odd_run_count_closes_with_the_end_marker(void)
{
    uint32_t w[] = { LIRC_MODE2_PULSE | 300, LIRC_MODE2_SPACE | 200, LIRC_MODE2_PULSE | 100 };
    rf_tx_pack_t p;
    rf_tx_pack_init(&p, w, 3);
    uint32_t syms[4];
    bool done;
    size_t n = rf_tx_pack_step(&p, syms, 4, &done);
    CHECK(done);
    CHECK_INT(n, 2);
    CHECK_INT(SYM_D1(syms[1]), 0);
    CHECK_INT(SYM_L1(syms[1]), 0);
}

static void test_receiver_tags_and_zero_runs_are_skipped_and_unaligned_is_read(void)
{
    uint8_t buf[1 + 5 * 4];
    uint32_t w[] = { LIRC_MODE2_TIMEOUT | 12000, LIRC_MODE2_PULSE | 0,
                     LIRC_MODE2_PULSE | 250, LIRC_MODE2_OVERFLOW, LIRC_MODE2_SPACE | 750 };
    memcpy(buf + 1, w, sizeof(w));
    rf_tx_pack_t p;
    rf_tx_pack_init(&p, buf + 1, 5);
    uint32_t syms[4];
    bool done;
    size_t n = rf_tx_pack_step(&p, syms, 4, &done);
    CHECK(done);
    CHECK_INT(n, 1);
    CHECK_INT(SYM_D0(syms[0]), 250);
    CHECK_INT(SYM_L0(syms[0]), 1);
    CHECK_INT(SYM_D1(syms[0]), 750);
    CHECK_INT(SYM_L1(syms[0]), 0);
    CHECK_INT(rf_tx_total_us(buf + 1, 5), 1000);
}

static void test_a_full_buffer_resumes_where_it_stopped(void)
{
    uint32_t w[6];
    for (int i = 0; i < 6; i++)
        w[i] = ((i % 2) ? LIRC_MODE2_SPACE : LIRC_MODE2_PULSE) | (uint32_t)(10 + i);
    rf_tx_pack_t p;
    rf_tx_pack_init(&p, w, 6);
    uint32_t a[1], b[4];
    bool done;
    CHECK_INT(rf_tx_pack_step(&p, a, 1, &done), 1);
    CHECK(!done);
    CHECK_INT(rf_tx_pack_step(&p, b, 4, &done), 2);
    CHECK(done);
    CHECK_INT(SYM_D0(b[0]), 12);
    CHECK_INT(SYM_D0(b[1]), 14);
    CHECK_INT(rf_tx_pack_step(&p, b, 4, &done), 0);
    CHECK(done);
}

/* A write goes out in pieces, so a stop is seen and progress marked between two: a piece
 * reaches its budget and ends on a SPACE, never inside a mark. */
static void test_a_write_is_cut_in_pieces_that_end_on_a_space(void)
{
    uint32_t w[] = {
        LIRC_MODE2_PULSE | 9000, LIRC_MODE2_SPACE | 4500,
        LIRC_MODE2_PULSE | 560,  LIRC_MODE2_SPACE | 560,
        LIRC_MODE2_PULSE | 560,  LIRC_MODE2_SPACE | 600000,
        LIRC_MODE2_PULSE | 560,  LIRC_MODE2_SPACE | 600000,
        LIRC_MODE2_PULSE | 560,
    };
    CHECK_INT(rf_tx_piece_words(w, 9, 1000000), 8);       /* 1.2 s reached on the 8th word, a space */
    CHECK_INT(rf_tx_piece_words(w + 8, 1, 1000000), 1);   /* the rest is shorter than the budget */
    CHECK_INT(rf_tx_piece_words(w, 9, 5000), 2);          /* budget reached on a space */
    CHECK_INT(rf_tx_piece_words(w, 9, 20000000), 9);      /* never reached: the whole list */
    CHECK_INT(rf_tx_piece_words(w, 1, 1), 1);             /* a lone mark is sent as it is */
    CHECK_INT(rf_tx_piece_words(w, 0, 1), 0);

    size_t at = 0, pieces = 0;
    while (at < 9) {
        at += rf_tx_piece_words(w + at, 9 - at, 1000000);
        pieces++;
    }
    CHECK_INT(at, 9);
    CHECK_INT(pieces, 2);
}

static void test_a_word_longer_than_the_bound_is_refused(void)
{
    uint32_t ok[]  = { LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 4000000 };
    uint32_t bad[] = { LIRC_MODE2_PULSE | 560, LIRC_MODE2_SPACE | 4000001 };
    uint32_t big[] = { LIRC_MODE2_TIMEOUT | 0xFFFFFF };
    CHECK(rf_tx_words_within(ok, 2, 4000000));
    CHECK(!rf_tx_words_within(bad, 2, 4000000));
    CHECK(rf_tx_words_within(big, 1, 4000000));          /* only pulses and spaces are sent */
}

typedef struct {
    unsigned pieces, progress;
    size_t   words;
    size_t   biggest;
    unsigned stop_after;     /* pieces sent before a stop is pending, 0: never */
    unsigned fail_at;        /* 1-based piece the sender refuses, 0: none */
} send_log_t;

static int log_send(void *ctx, const void *words, size_t n)
{
    send_log_t *l = ctx;
    (void)words;
    l->pieces++;
    if (l->fail_at && l->pieces == l->fail_at) return -EIO;
    l->words += n;
    if (n > l->biggest) l->biggest = n;
    return 0;
}

static bool log_stopped(void *ctx)
{
    send_log_t *l = ctx;
    return l->stop_after && l->pieces >= l->stop_after;
}

static void log_progress(void *ctx)
{
    ((send_log_t *)ctx)->progress++;
}

static long send_list(send_log_t *l, size_t pairs)
{
    static uint32_t w[2048];
    for (size_t i = 0; i < pairs; i++) {
        w[2 * i]     = LIRC_MODE2_PULSE | 560;
        w[2 * i + 1] = LIRC_MODE2_SPACE | 400000;
    }
    rf_tx_ops_t ops = { log_send, log_stopped, log_progress, l };
    return rf_tx_send_pieces(w, 2 * pairs, 1000000, &ops);
}

/* A long list goes out in pieces, each one progress, and a stop ends it between two. */
static void test_a_long_list_is_sent_in_pieces_with_progress_and_a_stop_between(void)
{
    send_log_t l = { 0 };
    CHECK_INT(send_list(&l, 1000), 2000);
    CHECK_INT(l.words, 2000);
    CHECK(l.pieces >= 300);
    CHECK_INT(l.progress, l.pieces);
    CHECK(l.biggest <= 8);

    send_log_t s = { .stop_after = 4 };
    CHECK_INT(send_list(&s, 1000), (long)s.words);
    CHECK_INT(s.pieces, 4);
    CHECK_INT(s.progress, 4);

    send_log_t st = { .stop_after = 1 };            /* a stop pending from the start: one piece goes out */
    CHECK(send_list(&st, 1000) > 0);
    CHECK_INT(st.pieces, 1);
}

static void test_a_failed_piece_is_an_error_only_when_nothing_went_out(void)
{
    send_log_t first = { .fail_at = 1 };
    CHECK_INT(send_list(&first, 10), -EIO);
    send_log_t later = { .fail_at = 3 };
    CHECK_INT(send_list(&later, 10), (long)later.words);
    CHECK(later.words > 0);
}

int main(void)
{
    test_a_long_list_is_sent_in_pieces_with_progress_and_a_stop_between();
    test_a_failed_piece_is_an_error_only_when_nothing_went_out();
    test_a_write_is_cut_in_pieces_that_end_on_a_space();
    test_a_word_longer_than_the_bound_is_refused();
    test_more_samples_than_one_rmt_buffer_come_out_in_order();
    test_a_long_run_is_split_not_clamped();
    test_a_50000_us_space_is_sent_in_full_as_idle();
    test_odd_run_count_closes_with_the_end_marker();
    test_receiver_tags_and_zero_runs_are_skipped_and_unaligned_is_read();
    test_a_full_buffer_resumes_where_it_stopped();
    return t_report("test_rf_tx_pack");
}
