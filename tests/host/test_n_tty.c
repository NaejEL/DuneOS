/*
 * The line discipline's pure unit (ADR 087), compiled from the shipped n_tty.c: ISIG with VINTR
 * and NOFLSH, ICRNL, bytes kept in order, a full queue, and the unit's isolation from every
 * driver, RTOS and SDK header.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/n_tty.h"
#include "tassert.h"

static struct termios tio;

static void fresh(tcflag_t iflag, tcflag_t lflag)
{
    memset(&tio, 0, sizeof(tio));
    tio.c_iflag = iflag;
    tio.c_lflag = lflag;
    tio.c_cc[VINTR] = 0x03;
}

static unsigned feed(n_tty_t *q, bool sig, const char *s, size_t *used)
{
    size_t u;
    unsigned f = n_tty_feed(q, &tio, sig, (const uint8_t *)s, strlen(s), &u);
    if (used) *used = u;
    return f;
}

static void drain(n_tty_t *q, char *out, size_t cap)
{
    size_t n = n_tty_read(q, (uint8_t *)out, cap - 1);
    out[n] = '\0';
}

static void test_vintr(void)
{
    n_tty_t q;
    char out[64];

    n_tty_init(&q);
    fresh(0, ISIG);
    CHECK_INT(feed(&q, true, "ab\x03" "cd", NULL), N_TTY_INTR);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "cd");

    n_tty_init(&q);
    CHECK_INT(feed(&q, true, "abc", NULL), 0);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "abc");

    n_tty_init(&q);                                  /* the owner's prompt: Ctrl-C is data */
    CHECK_INT(feed(&q, false, "a\x03" "b", NULL), 0);
    CHECK_INT(n_tty_len(&q), 3);
}

static void test_isig_off_passes_the_byte(void)
{
    n_tty_t q;
    char out[16];
    n_tty_init(&q);
    fresh(0, 0);
    CHECK_INT(feed(&q, true, "a\x03" "b", NULL), 0);
    CHECK_INT(n_tty_len(&q), 3);
    drain(&q, out, sizeof(out));
    CHECK(out[1] == 0x03);

    fresh(0, ISIG);
    n_tty_init(&q);
    CHECK_INT(feed(&q, false, "a\x03" "b", NULL), 0);   /* the owner at its prompt */
    CHECK_INT(n_tty_len(&q), 3);
}

static void test_other_vintr(void)
{
    n_tty_t q;
    char out[16];
    n_tty_init(&q);
    fresh(0, ISIG);
    tio.c_cc[VINTR] = 0x18;
    CHECK_INT(feed(&q, true, "a\x03" "b\x18" "c", NULL), N_TTY_INTR);
    drain(&q, out, sizeof(out));
    CHECK(strlen(out) == 1 && out[0] == 'c');
    CHECK_INT(feed(&q, true, "x\x03", NULL), 0);   /* 0x03 is data now */
    CHECK_INT(n_tty_len(&q), 2);

    tio.c_cc[VINTR] = 0;                           /* disabled */
    n_tty_init(&q);
    CHECK_INT(feed(&q, true, "\x03", NULL), 0);
    CHECK_INT(n_tty_len(&q), 1);

    const uint8_t nul[3] = { 'a', 0, 'b' };        /* a disabled VINTR is not the NUL byte */
    size_t u;
    n_tty_init(&q);
    CHECK_INT(n_tty_feed(&q, &tio, true, nul, sizeof(nul), &u), 0);
    CHECK_INT(n_tty_len(&q), 3);
}

static void test_flush_and_noflsh(void)
{
    n_tty_t q;
    char out[32];

    n_tty_init(&q);
    fresh(0, ISIG);
    feed(&q, true, "typed", NULL);
    CHECK_INT(feed(&q, true, "\x03" "next", NULL), N_TTY_INTR);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "next");

    n_tty_init(&q);
    fresh(0, ISIG | NOFLSH);
    feed(&q, true, "typed", NULL);
    CHECK_INT(feed(&q, true, "\x03" "next", NULL), N_TTY_INTR);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "typednext");
}

static void test_order_across_calls(void)
{
    n_tty_t q;
    char out[64];
    n_tty_init(&q);
    fresh(0, ISIG);
    feed(&q, true, "one", NULL);
    feed(&q, true, "\x03", NULL);
    feed(&q, true, "two", NULL);
    feed(&q, true, "three", NULL);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "twothree");
}

static void test_icrnl(void)
{
    n_tty_t q;
    char out[16];
    n_tty_init(&q);
    fresh(ICRNL, ISIG);
    feed(&q, true, "a\rb\n", NULL);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "a\nb\n");

    fresh(0, ISIG);
    n_tty_init(&q);
    feed(&q, true, "a\r", NULL);
    drain(&q, out, sizeof(out));
    CHECK_STR(out, "a\r");
}

static void test_full_queue(void)
{
    n_tty_t q;
    uint8_t fill[N_TTY_QSIZE + 50];
    size_t used;
    char out[8];

    memset(fill, 'x', sizeof(fill));
    n_tty_init(&q);
    fresh(0, ISIG);
    /* with ISIG the excess is dropped, and a later VINTR is still seen */
    CHECK_INT(n_tty_feed(&q, &tio, true, fill, sizeof(fill), &used), 0);
    CHECK_INT(used, sizeof(fill));
    CHECK_INT(n_tty_len(&q), N_TTY_QSIZE);
    uint8_t c = 0x03;
    CHECK_INT(n_tty_feed(&q, &tio, true, &c, 1, &used), N_TTY_INTR);
    CHECK_INT(n_tty_len(&q), 0);

    /* without it the line's own flow control stays: the rest is left to the caller */
    n_tty_init(&q);
    fresh(0, 0);
    CHECK_INT(n_tty_feed(&q, &tio, true, fill, sizeof(fill), &used), 0);
    CHECK_INT(used, N_TTY_QSIZE);
    CHECK_INT(n_tty_room(&q), 0);
    n_tty_read(&q, (uint8_t *)out, 4);
    CHECK_INT(n_tty_room(&q), 4);
}

static void test_wraps_around(void)
{
    n_tty_t q;
    char out[300];
    uint8_t blk[200];
    memset(blk, 'a', sizeof(blk));
    n_tty_init(&q);
    fresh(0, ISIG);
    size_t used;
    n_tty_feed(&q, &tio, true, blk, sizeof(blk), &used);
    n_tty_read(&q, (uint8_t *)out, 150);
    memset(blk, 'b', sizeof(blk));
    n_tty_feed(&q, &tio, true, blk, sizeof(blk), &used);
    CHECK_INT(n_tty_len(&q), 250);
    CHECK_INT((int)n_tty_read(&q, (uint8_t *)out, sizeof(out)), 250);
    CHECK(out[49] == 'a' && out[50] == 'b' && out[249] == 'b');
}

static void test_isolation(void)
{
    static const char *const files[] = { N_TTY_SRC, N_TTY_HDR };
    static const char *const allowed[] = {
        "duneos/n_tty.h", "duneos/termios.h", "stdbool.h", "stddef.h", "stdint.h",
    };
    for (size_t f = 0; f < sizeof(files) / sizeof(files[0]); f++) {
        FILE *fp = fopen(files[f], "r");
        CHECK(fp != NULL);
        if (!fp) continue;
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            char *p = strstr(line, "#include");
            if (!p) continue;
            char *a = strpbrk(p, "\"<");
            CHECK(a != NULL);
            if (!a) continue;
            char *e = strpbrk(a + 1, "\">");
            if (e) *e = '\0';
            bool ok = false;
            for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++)
                ok = ok || strcmp(a + 1, allowed[i]) == 0;
            if (!ok) fprintf(stderr, "  include of %s in %s\n", a + 1, files[f]);
            CHECK(ok);
        }
        fclose(fp);
    }
}

int main(void)
{
    test_vintr();
    test_isig_off_passes_the_byte();
    test_other_vintr();
    test_flush_and_noflsh();
    test_order_across_calls();
    test_icrnl();
    test_full_queue();
    test_wraps_around();
    test_isolation();
    return t_report("test_n_tty");
}
