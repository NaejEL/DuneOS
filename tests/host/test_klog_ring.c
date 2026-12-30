/*
 * kernel/duneos_kernel/src/klog_ring.c — RAM-03, the pure ring behind klog.c,
 * compiled from the shipped source. Every case runs on a capacity that is not
 * a power of two.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/klog.h"
#include "duneos/klog_ring.h"
#include "tassert.h"

#define CAP 100u

typedef struct {
    klog_ring_hdr_t hdr;
    char            data[CAP];
} store_t;

static klog_ring_t view(store_t *s)
{
    klog_ring_t r = { &s->hdr, s->data, CAP };
    return r;
}

static void put_str(const klog_ring_t *r, const char *s)
{
    klog_ring_append(r, s, strlen(s));
}

static void test_zeroed_memory_is_cold(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    CHECK(!klog_ring_hdr_ok(&s.hdr, CAP));
    CHECK(!klog_ring_attach(&r));
    CHECK(klog_ring_hdr_ok(&s.hdr, CAP));
    CHECK_INT(klog_ring_pos_write(&r), 0);
    CHECK(klog_ring_attach(&r));
}

static uint32_t xorshift(uint32_t *st)
{
    uint32_t x = *st;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *st = x;
}

static void test_random_garbage_is_cold(void)
{
    uint32_t st = 0x12345678u;
    int accepted = 0;
    for (int i = 0; i < 5000; i++) {
        klog_ring_hdr_t h;
        h.magic     = xorshift(&st);
        h.version   = xorshift(&st);
        h.capacity  = xorshift(&st);
        h.check     = xorshift(&st);
        h.write_abs = xorshift(&st);
        if (klog_ring_hdr_ok(&h, CAP)) accepted++;
    }
    CHECK_INT(accepted, 0);

    for (int i = 0; i < 1000; i++) {
        store_t s;
        for (size_t b = 0; b < sizeof s; b++) ((uint8_t *)&s)[b] = (uint8_t)xorshift(&st);
        klog_ring_t r = view(&s);
        CHECK(!klog_ring_attach(&r));
        CHECK_INT(klog_ring_pos_write(&r), 0);
    }
}

static void test_valid_header_is_warm(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    put_str(&r, "kept line\n");

    store_t copy = s;
    klog_ring_t r2 = view(&copy);
    CHECK(klog_ring_attach(&r2));
    CHECK_INT(klog_ring_pos_write(&r2), 10);
    char buf[32];
    size_t pos = 0;
    CHECK_INT(klog_ring_copy(&r2, &pos, buf, sizeof buf), 10);
    CHECK(memcmp(buf, "kept line\n", 10) == 0);
}

static void test_capacity_change_is_cold(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    put_str(&r, "old");
    CHECK(!klog_ring_hdr_ok(&s.hdr, CAP + 1));
    CHECK(!klog_ring_hdr_ok(&s.hdr, CAP - 1));
    klog_ring_t other = { &s.hdr, s.data, CAP - 1 };
    CHECK(!klog_ring_attach(&other));
    CHECK_INT(klog_ring_pos_write(&other), 0);
}

static void test_version_change_is_cold(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    put_str(&r, "old");
    s.hdr.version = KLOG_RING_VERSION + 1;
    CHECK(!klog_ring_attach(&r));
    CHECK_INT(klog_ring_pos_write(&r), 0);
    CHECK_INT(s.hdr.version, KLOG_RING_VERSION);
}

static void test_bad_check_word_is_cold(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    for (int bit = 0; bit < 32; bit++) {
        klog_ring_attach(&r);
        s.hdr.check ^= 1u << bit;
        CHECK(!klog_ring_hdr_ok(&s.hdr, CAP));
        CHECK(!klog_ring_attach(&r));
    }
    klog_ring_attach(&r);
    s.hdr.write_abs = 0xFFFFFFF0u;
    CHECK(klog_ring_hdr_ok(&s.hdr, CAP));
}

static void test_any_write_position_is_readable(void)
{
    uint32_t st = 0xC0FFEEu;
    uint32_t edges[] = { 0, 1, CAP - 1, CAP, CAP + 1, 2 * CAP, 0x7FFFFFFFu,
                         0x80000000u, 0xFFFFFFFEu, 0xFFFFFFFFu };
    for (int i = 0; i < 1000; i++) {
        uint32_t w = i < (int)(sizeof edges / sizeof edges[0]) ? edges[i] : xorshift(&st);
        /* Guard bytes either side of the storage catch any out-of-bounds access. */
        _Alignas(8) uint8_t arena[CAP + 2 * 16 + sizeof(klog_ring_hdr_t)];
        memset(arena, 0xAB, sizeof arena);
        klog_ring_hdr_t *hdr = (klog_ring_hdr_t *)arena;
        char *data = (char *)arena + sizeof *hdr + 16;
        klog_ring_t r = { hdr, data, CAP };
        klog_ring_hdr_reset(hdr, CAP);
        hdr->write_abs = w;
        memset(data, 'x', CAP);

        char buf[CAP * 2];
        size_t pos = 0;
        size_t n = klog_ring_copy(&r, &pos, buf, sizeof buf);
        CHECK_INT(n, klog_ring_pos_write(&r) - klog_ring_pos_oldest(&r));
        pos = xorshift(&st);
        n = klog_ring_copy(&r, &pos, buf, sizeof buf);
        CHECK(n <= CAP);
        klog_ring_put(&r, 'y');
        klog_ring_put(&r, 'z');
        for (int g = 0; g < 16; g++) {
            CHECK_INT(arena[sizeof *hdr + g], 0xAB);
            CHECK_INT(arena[sizeof *hdr + 16 + CAP + g], 0xAB);
        }
    }
}

static void test_append_wraps_at_capacity(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    char fill[CAP];
    memset(fill, 'a', sizeof fill);
    klog_ring_append(&r, fill, sizeof fill);
    CHECK_INT(klog_ring_pos_write(&r), CAP);
    CHECK_INT(klog_ring_pos_oldest(&r), 0);
    klog_ring_put(&r, 'B');
    CHECK_INT(s.data[0], 'B');
    CHECK_INT(klog_ring_pos_oldest(&r), 1);
    put_str(&r, "CD");
    CHECK_INT(s.data[1], 'C');
    CHECK_INT(s.data[2], 'D');
    CHECK_INT(s.data[3], 'a');
    CHECK_INT(klog_ring_pos_write(&r), CAP + 3);
}

static void test_read_across_wrap_is_oldest_first(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    for (unsigned i = 0; i < CAP + 37; i++) klog_ring_put(&r, (char)('a' + i % 26));

    char buf[CAP + 10];
    size_t pos = 0;
    size_t n = klog_ring_copy(&r, &pos, buf, sizeof buf);
    CHECK_INT(n, CAP);
    CHECK_INT(pos, CAP + 37);
    for (size_t i = 0; i < n; i++) CHECK_INT(buf[i], 'a' + (37 + i) % 26);

    pos = 40;
    n = klog_ring_copy(&r, &pos, buf, 10);
    CHECK_INT(n, 10);
    for (size_t i = 0; i < n; i++) CHECK_INT(buf[i], 'a' + (40 + i) % 26);
    CHECK_INT(pos, 50);
}

static void test_reader_behind_oldest_is_clamped(void)
{
    store_t s;
    memset(&s, 0, sizeof s);
    klog_ring_t r = view(&s);
    klog_ring_attach(&r);
    for (unsigned i = 0; i < 3 * CAP + 5; i++) klog_ring_put(&r, (char)('a' + i % 26));

    char buf[8];
    size_t pos = 3;
    size_t n = klog_ring_copy(&r, &pos, buf, sizeof buf);
    CHECK_INT(n, 8);
    size_t oldest = 2 * CAP + 5;
    CHECK_INT(pos, oldest + 8);
    for (size_t i = 0; i < n; i++) CHECK_INT(buf[i], 'a' + (oldest + i) % 26);

    pos = klog_ring_pos_write(&r);
    CHECK_INT(klog_ring_copy(&r, &pos, buf, sizeof buf), 0);
    pos = klog_ring_pos_write(&r) + 50;
    n = klog_ring_copy(&r, &pos, buf, sizeof buf);
    CHECK_INT(n, 8);
}

static void test_record_level_prefix(void)
{
    char level, out[KLOG_REC_TEXT_MAX + 1];
    CHECK_INT(klog_record_parse("hello\n", 6, &level, out, sizeof out), 5);
    CHECK_STR(out, "hello");
    CHECK_INT(level, 'I');
    const struct { const char *in; char lv; } cases[] = {
        { "<0>x", 'E' }, { "<3>x", 'E' }, { "<4>x", 'W' },
        { "<5>x", 'I' }, { "<6>x", 'I' }, { "<7>x", 'D' },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        CHECK_INT(klog_record_parse(cases[i].in, 4, &level, out, sizeof out), 1);
        CHECK_INT(level, cases[i].lv);
        CHECK_STR(out, "x");
    }
    klog_record_parse("<8>x", 4, &level, out, sizeof out);
    CHECK_STR(out, "<8>x");
    CHECK_INT(level, 'I');
    klog_record_parse("<4", 2, &level, out, sizeof out);
    CHECK_STR(out, "<4");
}

static void test_record_is_one_line(void)
{
    char level, out[KLOG_REC_TEXT_MAX + 1];
    CHECK_INT(klog_record_parse("a\nb\r\nc\n\n", 8, &level, out, sizeof out), 6);
    CHECK_STR(out, "a b  c");
    CHECK_INT(klog_record_parse("\n\n", 2, &level, out, sizeof out), 0);
    CHECK_INT(klog_record_parse("<4>\n", 4, &level, out, sizeof out), 0);
    CHECK_INT(klog_record_parse("a\0b", 3, &level, out, sizeof out), 3);
    CHECK_INT(out[1], ' ');
    CHECK_INT(klog_record_parse("x", 1, &level, out, 0), 0);
}

static void test_record_truncation(void)
{
    char level, out[KLOG_REC_TEXT_MAX + 1], big[400];
    memset(big, 'z', sizeof big);
    CHECK_INT(klog_record_parse(big, sizeof big, &level, out, sizeof out), KLOG_REC_TEXT_MAX);
    CHECK_INT(strlen(out), KLOG_REC_TEXT_MAX);
    char small[8];
    CHECK_INT(klog_record_parse(big, sizeof big, &level, small, sizeof small), 7);
    CHECK_INT(small[7], 0);
}

static void test_rate_limit(void)
{
    klog_rate_t r = {0};
    uint32_t dropped = 99;
    for (unsigned i = 0; i < KLOG_RATE_MAX; i++) {
        CHECK(klog_rate_admit(&r, 5000 + i, &dropped));
        CHECK_INT(dropped, 0);
    }
    CHECK(!klog_rate_admit(&r, 5500, &dropped));
    CHECK(!klog_rate_admit(&r, 5999, &dropped));
    CHECK(!klog_rate_admit(&r, 5999, &dropped));
    CHECK(klog_rate_admit(&r, 5000 + KLOG_RATE_WINDOW_MS, &dropped));
    CHECK_INT(dropped, 3);
    CHECK(klog_rate_admit(&r, 6001, &dropped));
    CHECK_INT(dropped, 0);
}

static void test_rate_window_survives_clock_wrap(void)
{
    klog_rate_t r = {0};
    uint32_t dropped;
    uint32_t t = 0xFFFFFF00u;
    for (unsigned i = 0; i < KLOG_RATE_MAX; i++) CHECK(klog_rate_admit(&r, t, &dropped));
    CHECK(!klog_rate_admit(&r, t + 100u, &dropped));
    CHECK(klog_rate_admit(&r, t + KLOG_RATE_WINDOW_MS, &dropped));
}

/* The previous boot's console text, read in pieces of `n`. */
static const char *prev_text(const klog_ring_t *r, size_t n)
{
    static char out[1024];
    size_t   len = 0;
    uint32_t at  = 0;
    char     piece[256];
    size_t   got;
    while ((got = klog_ring_prev_piece(r, &at, piece, n)) > 0 && len + got < sizeof(out)) {
        memcpy(out + len, piece, got);
        len += got;
    }
    out[len] = '\0';
    return out;
}

static void test_the_previous_boot_and_only_it(void)
{
    static struct {
        klog_ring_hdr_t hdr;
        char            data[400];
    } s;
    klog_ring_t r = { &s.hdr, s.data, sizeof(s.data) };
    size_t start, end;

    CHECK(!klog_ring_attach(&r));
    CHECK(!klog_ring_prev(&r, &start, &end));
    CHECK_STR(prev_text(&r, 64), "");
    put_str(&r, "I (9) cpu_start: Pro\n[I]12[a] first boot\n");

    CHECK(klog_ring_attach(&r));
    CHECK_STR(prev_text(&r, 64), "[    0.009000] cpu_start: Pro\n[    0.012000] a: first boot\n");
    put_str(&r, "[W]61002[duneos/vfs] SD ejected\nGuru Meditation\n\n[E]70[x] cut sho");

    CHECK(klog_ring_attach(&r));
    static const char *const want = "[   61.002000] duneos/vfs: SD ejected\n"
                                    "[   61.002000] Guru Meditation\n[   61.002000] \n"
                                    "[    0.070000] x: cut sho\n";
    CHECK_STR(prev_text(&r, 64), want);
    CHECK_STR(prev_text(&r, 128), want);

    /* This boot's lines push the previous one's out, whole lines at a time, then all. */
    size_t before = strlen(prev_text(&r, 64));
    for (int i = 0; i < 40; i++) {
        put_str(&r, "[I]1[k] twenty bytes\n");
        const char *t = prev_text(&r, 64);
        CHECK(strlen(t) <= before && (t[0] == '\0' || t[0] == '['));
        CHECK(strcmp(want + strlen(want) - strlen(t), t) == 0 || strstr(t, "0.000000] ") != NULL);
        before = strlen(t);
    }
    CHECK_INT(before, 0);
    CHECK(!klog_ring_prev(&r, &start, &end));
}

/* The size of a CardPuter's ring, 6 s after a reboot: the end of the previous boot is still there when
 * its file is looked up, and the launch of the command that reads it writes over it. The reader then
 * finds nothing, never a piece of this boot, wherever it had got to. */
static void test_a_short_boot_whose_log_goes_while_it_is_read(void)
{
    static struct {
        klog_ring_hdr_t hdr;
        char            data[7680];
    } s;
    klog_ring_t r = { &s.hdr, s.data, sizeof(s.data) };
    size_t start, end;
    char   line[160];

    CHECK(!klog_ring_attach(&r));
    for (int i = 0; i < 120; i++) {
        snprintf(line, sizeof(line), "[I]%d[duneos/loader] of the boot before, line %03d with \xe2\x80\x94 in it\n", i, i);
        put_str(&r, line);
    }
    CHECK(klog_ring_attach(&r));
    while (klog_ring_prev(&r, &start, &end) && end - start > 300)
        put_str(&r, "[I]5800[duneos/supervisor] launch mem: what a command writes when it starts\n");
    CHECK(klog_ring_prev(&r, &start, &end));
    CHECK(strstr(prev_text(&r, 128), "line 119 with") != NULL);

    uint32_t at = 0;
    char     piece[64];
    size_t   got = klog_ring_prev_piece(&r, &at, piece, sizeof(piece));     /* a read in the middle of a line */
    CHECK(got == sizeof(piece) && piece[0] == '[');
    for (int i = 0; i < 6; i++) put_str(&r, "[I]6209[duneos/supervisor] launch mem: 'cat' exec 1336 B, stack 5600 B\n");
    CHECK_INT(klog_ring_prev_piece(&r, &at, piece, sizeof(piece)), 0);
    CHECK(!klog_ring_prev(&r, &start, &end));
    CHECK_STR(prev_text(&r, 128), "");
}

static void test_head_parse(void)
{
    static const struct { const char *line; int timed; unsigned ms; int tag_len; int text; } c[] = {
        { "[I]5[t] x", 1, 5, 1, 8 },   { "[E]123456[duneos/vfs] y", 1, 123456, 10, 22 },
        { "[I][t] x", 0, 0, 0, 0 },    { "[I]5[t]x", 0, 0, 0, 0 }, { "[I]5", 0, 0, 0, 0 },
        { "", 0, 0, 0, 0 },            { "Backtrace: 0x4", 0, 0, 0, 0 },
        { "I (335) cpu_start: Pro cpu", 1, 335, 9, 19 },
        { "E (4294967295) task_wdt: x", 1, 4294967295u, 8, 25 },
        { "I (335) cpu_start:", 0, 0, 0, 0 },   { "I (335) two words: x", 0, 0, 0, 0 },
        { "I () tag: x", 0, 0, 0, 0 },          { "I (12a) tag: x", 0, 0, 0, 0 },
        { "X (335) tag: x", 0, 0, 0, 0 },       { "I (335) : x", 0, 0, 0, 0 },
        { "I (12345678901) tag: x", 0, 0, 0, 0 },
        { "assert failed: PC 0x400d5c45 in task main", 0, 0, 0, 0 },
        { "Guru Meditation Error: Core  0 panic'ed (LoadProhibited).", 0, 0, 0, 0 },
    };
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        klog_head_t h;
        klog_head_parse(c[i].line, strlen(c[i].line), &h);
        CHECK_INT(h.timed, c[i].timed);
        CHECK_INT(h.ms, c[i].ms);
        CHECK_INT(h.tag_len, c[i].tag_len);
        CHECK_INT(h.text, c[i].text);
    }
}

int main(void)
{
    test_record_level_prefix();
    test_record_is_one_line();
    test_record_truncation();
    test_rate_limit();
    test_rate_window_survives_clock_wrap();
    test_zeroed_memory_is_cold();
    test_random_garbage_is_cold();
    test_valid_header_is_warm();
    test_capacity_change_is_cold();
    test_version_change_is_cold();
    test_bad_check_word_is_cold();
    test_any_write_position_is_readable();
    test_append_wraps_at_capacity();
    test_read_across_wrap_is_oldest_first();
    test_reader_behind_oldest_is_clamped();
    test_the_previous_boot_and_only_it();
    test_a_short_boot_whose_log_goes_while_it_is_read();
    test_head_parse();
    return t_report("test_klog_ring");
}
