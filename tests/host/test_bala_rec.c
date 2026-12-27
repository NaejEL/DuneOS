/*
 * test_bala_rec.c — the run recording (apps/user/bala/bala_rec.c) on a fake card: a directory the
 * test creates, with the card's paths rooted in it.
 *
 * The golden file tests/host/data/bala_run_sample.csv is what test_golden_file builds, byte for
 * byte; BALA_REC_REGEN=1 rewrites it (after a version or column change).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "bala_rec.h"
#include "tassert.h"

#define GOLDEN "data/bala_run_sample.csv"

typedef struct {
    char root[64];
    bool sd;
    int  open_rc, mkdir_rc, write_fail_after;   /* a forced errno, 0 for none; writes before it fail */
    bool mkdir_lies;                            /* mkdir says 0 and keeps nothing */
    int  writes;
    int  reopens, reopen_rc, closes;
    unsigned rows_seen, rows_at_reopen;
    size_t max_write;                          /* the largest single write */
    char log[16][120];
    int  nlog;
} card_t;


static void full(card_t *c, const char *path, char *out, size_t n)
{
    snprintf(out, n, "%s%s", c->root, path);
}

static int c_mkdir(void *ctx, const char *path)
{
    card_t *c = ctx;
    if (c->mkdir_rc) return c->mkdir_rc;
    if (c->mkdir_lies) return 0;
    char f[160];
    full(c, path, f, sizeof(f));
    return mkdir(f, 0755) == 0 ? 0 : -errno;
}

static bool c_is_dir(void *ctx, const char *path)
{
    card_t *c = ctx;
    if (!strcmp(path, "/sd")) return c->sd;
    char f[160];
    full(c, path, f, sizeof(f));
    return access(f, F_OK) == 0;
}

static int c_open(void *ctx, const char *path)
{
    card_t *c = ctx;
    if (c->open_rc) return c->open_rc;
    char f[160];
    full(c, path, f, sizeof(f));
    int fd = open(f, O_WRONLY | O_CREAT | O_EXCL, 0644);
    return fd >= 0 ? fd : -errno;
}

static int c_write(void *ctx, int fd, const void *buf, size_t n)
{
    card_t *c = ctx;
    c->writes++;
    if (n > c->max_write) c->max_write = n;
    if (c->write_fail_after && c->writes > c->write_fail_after) return -EIO;
    ssize_t w = write(fd, buf, n);
    return w < 0 ? -errno : (int)w;
}

static int c_close(void *ctx, int fd)
{
    card_t *c = ctx;
    c->closes++;
    return close(fd) == 0 ? 0 : -errno;
}

static int c_reopen(void *ctx, int fd, const char *path)
{
    card_t *c = ctx;
    c->reopens++;
    c->rows_at_reopen = c->rows_seen;
    c->closes++;
    if (close(fd) != 0) return -errno;
    if (c->reopen_rc) return c->reopen_rc;
    char f[160];
    full(c, path, f, sizeof(f));
    int n = open(f, O_WRONLY | O_APPEND);
    return n >= 0 ? n : -errno;
}

static void c_log(void *ctx, const char *line)
{
    card_t *c = ctx;
    if (c->nlog < 16) snprintf(c->log[c->nlog++], sizeof(c->log[0]), "%s", line);
}

static bool logged(const card_t *c, const char *want)
{
    for (int i = 0; i < c->nlog; i++)
        if (!strcmp(c->log[i], want)) return true;
    return false;
}

static bool logged_prefix(const card_t *c, const char *want)
{
    for (int i = 0; i < c->nlog; i++)
        if (!strncmp(c->log[i], want, strlen(want))) return true;
    return false;
}

static void card_new(card_t *c)
{
    memset(c, 0, sizeof(*c));
    strcpy(c->root, "bala_rec_tmpXXXXXX");
    CHECK(mkdtemp(c->root) != NULL);
    char d[100];
    snprintf(d, sizeof(d), "%s/sd", c->root);
    CHECK_INT(mkdir(d, 0755), 0);
    c->sd = true;
}

static void card_free(card_t *c)
{
    char cmd[200];
    snprintf(cmd, sizeof(cmd), "rm -rf %s", c->root);
    CHECK_INT(system(cmd), 0);
}

static char *slurp(const char *path, long *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    CHECK(fread(b, 1, (size_t)n, f) == (size_t)n);
    b[n] = '\0';
    fclose(f);
    if (len) *len = n;
    return b;
}

static char *slurp_card(card_t *c, const char *path)
{
    char f[160];
    full(c, path, f, sizeof(f));
    return slurp(f, NULL);
}

static const float KV[BALA_NX] = { -0.449588f, -3.671036f, -3.434816f, -0.247334f, 0.275007f };

typedef struct {
    card_t          card;
    bala_conf_t     conf;
    bala_ring_t     ring;
    bala_rec_sample_t *mem;
    bala_recw_t     w;
    char           *buf;
} rig_t;

static void rig_new(rig_t *g, const bala_conf_t *conf)
{
    memset(g, 0, sizeof(*g));
    card_new(&g->card);
    g->conf = *conf;
    unsigned n = bala_rec_ring_samples(&g->conf);
    g->mem = malloc(n * sizeof(*g->mem));
    bala_ring_init(&g->ring, g->mem, n);
    g->buf = malloc(bala_rec_buf_bytes(&g->conf));
    bala_rec_io_t io = { &g->card, c_is_dir, c_mkdir, c_open, c_write, c_close, c_log, NULL, NULL };
    bala_recw_init(&g->w, &io, &g->conf, KV, "test0001", &g->ring, g->buf);
}

static void rig_free(rig_t *g)
{
    card_free(&g->card);
    free(g->mem);
    free(g->buf);
}

static bala_rec_sample_t sample(uint32_t t)
{
    bala_rec_sample_t s;
    memset(&s, 0, sizeof(s));
    s.t_ms = t;
    s.dt_us = 10000;
    s.gain_pct = 100;
    s.mode = BALA_RUN;
    s.lean_cdeg = (int16_t)(t % 200) - 100;
    s.rate_cdps = -5;
    s.pos_mm = 12;
    s.vel_mmps = -3;
    s.u_l = 250;
    s.u_r = -250;
    s.c_l = 320;
    s.c_r = -320;
    s.trim_user_cdeg = 50;
    s.trim_learned_cdeg = -10;
    s.cmd_speed = 400;
    s.cmd_turn = -100;
    s.src = 2;
    return s;
}

static void test_ring_never_blocks_and_counts_drops(void)
{
    bala_rec_sample_t mem[4], s = sample(0), out;
    bala_ring_t r;
    bala_ring_init(&r, mem, 4);
    for (uint32_t i = 0; i < 10; i++) {
        s.t_ms = i;
        bala_ring_push(&r, &s);
    }
    CHECK_INT(bala_ring_drops(&r), 6);
    for (uint32_t i = 0; i < 4; i++) {
        CHECK(bala_ring_pop(&r, &out));
        CHECK_INT(out.t_ms, i);
    }
    CHECK(!bala_ring_pop(&r, &out));
    s.t_ms = 99;
    bala_ring_push(&r, &s);
    CHECK(bala_ring_pop(&r, &out));
    CHECK_INT(out.t_ms, 99);
    CHECK_INT(bala_ring_drops(&r), 6);
}

static void test_the_pool_bound_holds_for_every_rate_and_buffer(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_rec_ring_samples(&c), 150);
    CHECK(bala_rec_ring_samples(&c) * sizeof(bala_rec_sample_t) + bala_rec_buf_bytes(&c) <= BALA_REC_POOL_MAX);
    for (int rate = 50; rate <= 200; rate += 50) {
        for (int ms = 200; ms <= 5000; ms += 1200) {
            for (int chunk = 256; chunk <= 2048; chunk += 896) {
                c.rate_hz = rate;
                c.rec_buf_ms = ms;
                c.rec_chunk = chunk;
                CHECK(bala_rec_ring_samples(&c) * sizeof(bala_rec_sample_t) + bala_rec_buf_bytes(&c) <= BALA_REC_POOL_MAX);
                CHECK(bala_rec_ring_samples(&c) >= 10);
            }
        }
    }
    CHECK(BALA_REC_BUF_MIN > BALA_CONF_TEXT_MAX);
}

/* The card is told at least once per second of data to put the file on the medium, so a power cut loses
 * about a second plus what the ring holds, and the file stays whole across every reopen. */
static void test_the_file_is_put_on_the_card_once_per_second_of_data(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.reopen = c_reopen;
    bala_recw_open(&g.w);
    CHECK_INT(g.card.reopens, 0);
    unsigned rows = 5 * (unsigned)c.rate_hz;
    unsigned worst_gap = 0, last = 0;
    for (unsigned i = 0; i < rows; i++) {
        bala_rec_sample_t s = sample(i * 10);
        bala_ring_push(&g.ring, &s);
        g.card.rows_seen = i + 1;
        bala_recw_service(&g.w);
        if (g.card.reopens && g.card.rows_at_reopen != last) {
            if (g.card.rows_at_reopen - last > worst_gap) worst_gap = g.card.rows_at_reopen - last;
            last = g.card.rows_at_reopen;
        }
    }
    CHECK(g.card.reopens >= 4);
    CHECK(g.card.reopens <= 5);
    CHECK(worst_gap >= (unsigned)c.rate_hz && worst_gap <= (unsigned)c.rate_hz + 20);
    bala_recw_close(&g.w);
    CHECK_INT(g.w.state, BALA_REC_CLOSED);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        unsigned lines = 0;
        for (const char *p = strchr(got, '\n'); p; p = strchr(p + 1, '\n')) lines++;
        CHECK(strstr(got, "# end rows=500 drops=0\n") != NULL);
        CHECK(lines > rows);
        free(got);
    }
    rig_free(&g);
}

/* A fall must be on the card before anything can reset the board: sync puts the ring's rows in the file and
 * reopens it, whatever the time since the last sync, and a later close still ends the file once. */
static void test_a_sync_puts_the_pending_rows_on_the_card(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.reopen = c_reopen;
    bala_recw_open(&g.w);
    for (unsigned i = 0; i < 40; i++) {
        bala_rec_sample_t s = sample(i * 10);
        bala_ring_push(&g.ring, &s);
    }
    bala_rec_sample_t f = sample(400);
    f.mode = BALA_FALLEN;
    bala_ring_push(&g.ring, &f);
    int reopens = g.card.reopens;
    bala_recw_sync(&g.w);
    CHECK_INT(g.card.reopens, reopens + 1);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        CHECK(strstr(got, "\n400,FALLEN,") != NULL);
        CHECK(strstr(got, "# end") == NULL);
        free(got);
    }
    bala_recw_close(&g.w);
    got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        CHECK(strstr(got, "# end rows=41 drops=0\n") != NULL);
        CHECK(strstr(strstr(got, "# end") + 1, "# end") == NULL);
        free(got);
    }
    rig_free(&g);
}

static void test_a_sync_with_no_card_or_no_reopen_hook_is_harmless(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    bala_recw_sync(&g.w);
    bala_recw_open(&g.w);
    bala_rec_sample_t s = sample(0);
    bala_ring_push(&g.ring, &s);
    bala_recw_sync(&g.w);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        CHECK(strstr(got, "\n0,RUN,") != NULL);
        free(got);
    }
    bala_recw_close(&g.w);
    CHECK_INT(g.w.state, BALA_REC_CLOSED);
    rig_free(&g);

    rig_new(&g, &c);
    g.card.sd = false;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_SKIPPED);
    bala_recw_sync(&g.w);
    CHECK_INT(g.w.state, BALA_REC_SKIPPED);
    rig_free(&g);
}

/* Back, a fall followed by Back, and the time limit all leave through the same close: the rows the control
 * thread pushed up to the last period are in the file, one footer says how many. */
static void test_closing_after_a_timed_run_keeps_every_row(void)
{
    bala_conf_t c = bala_conf_default();
    CHECK_INT(bala_conf_parse(&c, "max_run_s = 15\n"), 0);
    rig_t g;
    rig_new(&g, &c);
    g.w.io.reopen = c_reopen;
    bala_recw_open(&g.w);
    unsigned rows = 15 * (unsigned)c.rate_hz;
    for (unsigned i = 0; i < rows; i++) {
        bala_rec_sample_t s = sample(i * 10);
        bala_ring_push(&g.ring, &s);
        bala_recw_service(&g.w);
    }
    CHECK(bala_conf_limit_reached(&c, rows * 10));
    bala_recw_close(&g.w);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        char want[48];
        snprintf(want, sizeof(want), "# end rows=%u drops=0\n", rows);
        CHECK(strstr(got, want) != NULL);
        CHECK(strstr(got, "\n14990,RUN,") != NULL);
        free(got);
    }
    rig_free(&g);
}

/* What the launch said about bala.conf is in every part's header, under `# conf_note`; with nothing to say there is no line. */
static void test_the_header_carries_what_the_launch_said_about_the_conf(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    bala_recw_note(&g.w, "rejected: k_rate");
    bala_recw_open(&g.w);
    bala_recw_close(&g.w);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    const char *k = strstr(got, "# K ");
    const char *n = strstr(got, "# conf_note rejected: k_rate\n");
    CHECK(k != NULL && n != NULL && n > k);
    free(got);
    rig_free(&g);

    rig_new(&g, &c);
    bala_recw_note(&g.w, "");
    bala_recw_open(&g.w);
    bala_recw_close(&g.w);
    got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL && strstr(got, "conf_note") == NULL);
    free(got);
    rig_free(&g);
}

static void test_a_failed_reopen_fails_the_recording_and_closes_nothing_twice(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.reopen = c_reopen;
    bala_recw_open(&g.w);
    g.card.reopen_rc = -EIO;
    for (unsigned i = 0; i < 2 * (unsigned)c.rate_hz; i++) {
        bala_rec_sample_t s = sample(i * 10);
        bala_ring_push(&g.ring, &s);
        bala_recw_service(&g.w);
    }
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    CHECK(logged(&g.card, "bala: rec failed: sync errno 5"));
    CHECK_INT(g.card.closes, 1);
    bala_recw_close(&g.w);
    CHECK_INT(g.card.closes, 1);
    rig_free(&g);
}

static void test_golden_file(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_ON);
    for (uint32_t i = 0; i < 4; i++) {
        bala_rec_sample_t s = sample(i * 10);
        s.mode = i < 2 ? BALA_ARMING : BALA_RUN;
        s.fault = i == 3 ? BALA_FAULT_RUNAWAY : 0;
        bala_ring_push(&g.ring, &s);
    }
    bala_recw_service(&g.w);
    bala_recw_close(&g.w);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (getenv("BALA_REC_REGEN")) {
        FILE *f = fopen(GOLDEN, "wb");
        CHECK(f != NULL);
        fputs(got, f);
        fclose(f);
    }
    char *want = slurp(GOLDEN, NULL);
    CHECK(want != NULL);
    if (got && want) CHECK_STR(got, want);

    /* the header: the conf text as bala_conf_write makes it, each line behind "# " */
    char text[BALA_CONF_TEXT_MAX];
    int n = bala_conf_write(&c, text, sizeof(text));
    CHECK(n > 0);
    char *p = got ? strstr(got, "# conf\n") : NULL;
    CHECK(p != NULL);
    if (p) {
        p += strlen("# conf\n");
        const char *t = text;
        while (*t) {
            const char *nl = strchr(t, '\n');
            CHECK(strncmp(p, "# ", 2) == 0);
            CHECK(strncmp(p + 2, t, (size_t)(nl - t) + 1) == 0);
            p += 2 + (nl - t) + 1;
            t = nl + 1;
        }
    }
    if (got) {
        CHECK(strstr(got, "# build test0001\n") != NULL);
        CHECK(strstr(got, "# rate_hz 100\n") != NULL);
        CHECK(strstr(got, "# K -0.449588 -3.671036 -3.434816 -0.247334 0.275007\n") != NULL);
        CHECK(strstr(got, "# abi ") != NULL && strstr(got, "# version ") != NULL);
        CHECK(strstr(got, "\nt_ms,mode,fault,lean_cdeg,rate_cdps,pos_mm,vel_mmps,u_l,u_r,c_l,c_r,gain_pct,"
                          "trim_user_cdeg,trim_learned_cdeg,cmd_speed,cmd_turn,src,dt_us\n") != NULL);
        /* every column of one row, in order */
        CHECK(strstr(got, "\n10,ARMING,0,-90,-5,12,-3,250,-250,320,-320,100,50,-10,400,-100,2,10000\n") != NULL);
        CHECK(strstr(got, "\n30,RUN,3,-70,-5,12,-3,250,-250,320,-320,100,50,-10,400,-100,2,10000\n") != NULL);
        size_t len = strlen(got);
        CHECK(len > 30 && strcmp(got + len - strlen("# end rows=4 drops=0\n"), "# end rows=4 drops=0\n") == 0);
    }
    free(got);
    free(want);
    rig_free(&g);
}

static void test_ten_thousand_rows_in_order_with_no_drops(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    bala_recw_open(&g.w);
    for (uint32_t i = 0; i < 10000; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
        if (i % 10 == 9) bala_recw_service(&g.w);
    }
    bala_recw_close(&g.w);
    CHECK_INT(bala_ring_drops(&g.ring), 0);
    CHECK_INT(g.w.rows, 10000);
    FILE *f = NULL;
    unsigned part = 0, expect = 0;
    long total = 0;
    for (;; part++) {
        char path[160];
        snprintf(path, sizeof(path), "%s/sd/bala/0000-%u.csv", g.card.root, part);
        f = fopen(path, "r");
        if (!f) break;
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (line[0] == '#' || line[0] == 't') continue;
            CHECK_INT(strtoul(line, NULL, 10), expect);
            expect++;
            total++;
        }
        fclose(f);
    }
    CHECK_INT(total, 10000);
    CHECK_INT(expect, 10000);
    CHECK(logged_prefix(&g.card, "bala: rec /sd/bala/0000-0.csv closed") || part > 1);
    rig_free(&g);
}

/* The interface may turn slower than 10 Hz: with the default rec_chunk, a tick that finds the ring more
 * than a quarter full writes up to four chunks, which keeps up at 150, 200 or 300 ms between calls. */
static void test_a_slow_interface_loop_still_drops_nothing(void)
{
    static const unsigned gap[] = { 15, 20, 30 };   /* samples pushed between two service calls, at 100 Hz */
    for (unsigned k = 0; k < sizeof(gap) / sizeof(gap[0]); k++) {
        bala_conf_t c = bala_conf_default();
        rig_t g;
        rig_new(&g, &c);
        bala_recw_open(&g.w);
        for (uint32_t i = 0; i < 6000; i++) {
            bala_rec_sample_t s = sample(i);
            bala_ring_push(&g.ring, &s);
            if (i % gap[k] == gap[k] - 1) bala_recw_service(&g.w);
        }
        bala_recw_close(&g.w);
        CHECK_INT(bala_ring_drops(&g.ring), 0);
        CHECK_INT(g.w.rows, 6000);
        rig_free(&g);
    }
}

/* The live file starts over on a row: the cut is through the first newline of the piece. */
static void test_the_live_file_restarts_on_a_row(void)
{
    const char piece[] = "12,RUN,0\n13,RUN,0\n14,RU";
    CHECK_INT(bala_live_cut(piece, strlen(piece)), 9);
    CHECK_INT(bala_live_cut(piece, 5), 5);
    CHECK_INT(bala_live_cut("\nabc", 4), 1);
    CHECK_INT(bala_live_cut("abc", 0), 0);
    CHECK_INT(strcmp(piece + bala_live_cut(piece, strlen(piece)), "13,RUN,0\n14,RU"), 0);
}

static char   s_live[1 << 16];
static size_t s_live_n, s_live_calls, s_live_max;

static void c_live(void *ctx, const void *buf, size_t n)
{
    (void)ctx;
    memcpy(s_live + s_live_n, buf, n);
    s_live_n += n;
    s_live_calls++;
    if (n > s_live_max) s_live_max = n;
}

static void test_the_live_sink_gets_the_bytes_the_file_gets_in_small_pieces(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.live = c_live;
    s_live_n = s_live_calls = s_live_max = 0;
    bala_recw_open(&g.w);
    for (uint32_t i = 0; i < 40; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
    }
    bala_recw_service(&g.w);
    bala_recw_close(&g.w);
    char *file = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(file != NULL);
    CHECK_INT(s_live_n, strlen(file));
    CHECK(memcmp(s_live, file, s_live_n) == 0);
    CHECK(s_live_max <= BALA_REC_LIVE_PIECE);
    CHECK(s_live_calls > 1);
    free(file);
    rig_free(&g);
}

static void test_a_stalled_writer_never_blocks_the_loop(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    bala_recw_open(&g.w);
    unsigned cap = g.ring.cap;
    /* no drain for three times what the ring holds */
    for (uint32_t i = 0; i < 3 * cap; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
    }
    CHECK_INT(bala_ring_drops(&g.ring), 2 * cap);
    bala_recw_close(&g.w);
    char *got = slurp_card(&g.card, "/sd/bala/0000-0.csv");
    CHECK(got != NULL);
    if (got) {
        char tail[48];
        snprintf(tail, sizeof(tail), "# end rows=%u drops=%u\n", cap, 2 * cap);
        CHECK(strcmp(got + strlen(got) - strlen(tail), tail) == 0);
        unsigned expect = 0;
        for (char *l = strstr(got, "\n0,"); l && expect < cap; l = strchr(l + 1, '\n')) {
            if (l[1] == '#') break;
            CHECK_INT(strtoul(l + 1, NULL, 10), expect);
            expect++;
        }
        CHECK_INT(expect, cap);
    }
    free(got);
    rig_free(&g);
}

static void test_the_recording_splits_by_size_and_keeps_its_header(void)
{
    bala_conf_t c = bala_conf_default();
    c.rec_split_kb = 64;
    rig_t g;
    rig_new(&g, &c);
    bala_recw_open(&g.w);
    for (uint32_t i = 0; i < 3000; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
        if (i % 10 == 9) bala_recw_service(&g.w);
    }
    bala_recw_close(&g.w);
    CHECK(g.w.part >= 2);
    unsigned expect = 0;
    for (unsigned part = 0; part <= g.w.part; part++) {
        char path[64];
        snprintf(path, sizeof(path), "/sd/bala/0000-%u.csv", part);
        char *got = slurp_card(&g.card, path);
        CHECK(got != NULL);
        if (!got) continue;
        char head[48];
        snprintf(head, sizeof(head), "# bala run 0000 part %u\n# conf\n", part);
        CHECK(strncmp(got, head, strlen(head)) == 0);
        CHECK(strstr(got, "# build test0001\n") != NULL);
        size_t len = strlen(got);
        if (part < g.w.part) CHECK(strcmp(got + len - 7, "# cont\n") == 0);
        else CHECK(strstr(got + len - 40, "# end rows=") != NULL);
        for (char *l = strstr(got, "dt_us\n"); l; ) {
            l = strchr(l, '\n') + 1;
            if (*l == '#' || *l == '\0') break;
            CHECK_INT(strtoul(l, NULL, 10), expect);
            expect++;
        }
        free(got);
    }
    CHECK_INT(expect, 3000);
    /* The exception to rec_chunk: the header of a part is written whole (the conf text and the
     * columns, at most the buffer), in the tick that opens the part. Rows never exceed rec_chunk. */
    CHECK(g.card.max_write <= bala_rec_buf_bytes(&c));
    CHECK(g.card.max_write > (size_t)c.rec_chunk / 2);
    CHECK(logged(&g.card, "bala: rec /sd/bala/0000-1.csv"));
    rig_free(&g);
}

static void test_the_next_free_run_number_is_taken(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    char d[100], f[120];
    snprintf(d, sizeof(d), "%s/sd/bala", g.card.root);
    CHECK_INT(mkdir(d, 0755), 0);
    for (int i = 0; i < 2; i++) {
        snprintf(f, sizeof(f), "%s/000%d-0.csv", d, i);
        FILE *fp = fopen(f, "w");
        CHECK(fp != NULL);
        fclose(fp);
    }
    bala_recw_open(&g.w);
    CHECK_INT(g.w.run, 2);
    CHECK_STR(g.w.path, "/sd/bala/0002-0.csv");
    bala_recw_close(&g.w);
    CHECK(logged(&g.card, "bala: rec /sd/bala/0002-0.csv"));
    CHECK(logged(&g.card, "bala: rec /sd/bala/0002-0.csv closed rows=0 drops=0"));
    rig_free(&g);
}

static void test_no_card_skips_and_writes_nothing(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.card.sd = false;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_SKIPPED);
    CHECK(logged(&g.card, "bala: rec skipped: no SD"));
    bala_rec_sample_t s = sample(1);
    bala_ring_push(&g.ring, &s);
    bala_recw_service(&g.w);
    bala_recw_close(&g.w);
    CHECK_INT(g.card.writes, 0);
    char p[120];
    snprintf(p, sizeof(p), "%s/sd/bala", g.card.root);
    CHECK(access(p, F_OK) != 0);
    rig_free(&g);
}

static void test_failures_are_logged_with_their_step_and_errno(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.card.mkdir_rc = -ENOSPC;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    CHECK(logged(&g.card, "bala: rec failed: mkdir errno 28"));
    rig_free(&g);

    rig_new(&g, &c);
    g.card.open_rc = -EACCES;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    CHECK(logged(&g.card, "bala: rec failed: open errno 13"));
    rig_free(&g);

    rig_new(&g, &c);
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_ON);
    g.card.write_fail_after = g.card.writes;
    bala_rec_sample_t s = sample(1);
    bala_ring_push(&g.ring, &s);
    bala_recw_service(&g.w);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    CHECK(logged(&g.card, "bala: rec failed: write errno 5"));
    bala_recw_close(&g.w);
    rig_free(&g);
}

static void test_a_missing_directory_is_created(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    char d[120];
    snprintf(d, sizeof(d), "%s/sd/bala", g.card.root);
    CHECK(access(d, F_OK) != 0);
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_ON);
    CHECK(access(d, F_OK) == 0);
    CHECK_STR(g.w.path, "/sd/bala/0000-0.csv");
    bala_recw_close(&g.w);
    CHECK(logged(&g.card, "bala: rec /sd/bala/0000-0.csv"));
    rig_free(&g);
}

/* F3: the live view used to be fed only by what reached the file, so a card that failed left
 * /tmp/bala.live empty. */
static void test_the_live_sink_is_fed_when_the_card_is_not(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.live = c_live;
    s_live_n = s_live_calls = s_live_max = 0;
    g.card.open_rc = -ENOENT;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    for (uint32_t i = 0; i < 10; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
    }
    bala_recw_service(&g.w);
    s_live[s_live_n] = '\0';
    CHECK(strstr(s_live, "t_ms,mode,fault,") != NULL);
    CHECK(strstr(s_live, "\n9,RUN,0,") != NULL);
    CHECK_INT(g.card.writes, 0);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    bala_recw_close(&g.w);
    rig_free(&g);

    rig_new(&g, &c);
    g.w.io.live = c_live;
    s_live_n = 0;
    g.card.sd = false;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_SKIPPED);
    bala_rec_sample_t s = sample(3);
    bala_ring_push(&g.ring, &s);
    bala_recw_service(&g.w);
    s_live[s_live_n] = '\0';
    CHECK(strstr(s_live, "\n3,RUN,0,") != NULL);
    CHECK_INT(g.card.writes, 0);
    rig_free(&g);
}

/* F1: a card that takes mkdir and keeps nothing is a failure of the mkdir step, not a later open error. */
static void test_a_mkdir_the_card_does_not_keep_is_a_failure(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.card.mkdir_lies = true;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_FAILED);
    CHECK(logged(&g.card, "bala: rec failed: mkdir errno 5"));
    CHECK(!logged_prefix(&g.card, "bala: rec failed: open"));
    rig_free(&g);
}

static size_t count_of(const char *hay, const char *needle)
{
    size_t k = 0;
    for (const char *p = strstr(hay, needle); p; p = strstr(p + 1, needle)) k++;
    return k;
}

/* A write that fails mid-run: the chunk that failed and every later one reach the live sink, with the
 * one header the sink already had. */
static void test_a_mid_run_write_failure_keeps_the_live_stream_whole(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.live = c_live;
    s_live_n = 0;
    bala_recw_open(&g.w);
    CHECK_INT(g.w.state, BALA_REC_ON);
    for (uint32_t i = 0; i < 30; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
        if (i == 9) bala_recw_service(&g.w);
        if (i == 19) {
            g.card.write_fail_after = g.card.writes;
            bala_recw_service(&g.w);
            CHECK_INT(g.w.state, BALA_REC_FAILED);
        }
    }
    bala_recw_service(&g.w);
    bala_recw_close(&g.w);
    s_live[s_live_n] = '\0';
    CHECK_INT(count_of(s_live, "# bala run"), 1);
    CHECK_INT(count_of(s_live, "t_ms,mode,"), 1);
    for (uint32_t i = 0; i < 30; i++) {
        char want[24];
        snprintf(want, sizeof(want), "\n%u,RUN,0,", i);
        CHECK_INT(count_of(s_live, want), 1);
    }
    CHECK(strstr(s_live, "# end rows=30 drops=0\n") != NULL);
    rig_free(&g);
}

/* A run with no file still says what the ring dropped: in the live footer when the sink has a
 * stream, in the log in every case. */
static void test_drops_are_reported_when_there_is_no_file(void)
{
    bala_conf_t c = bala_conf_default();
    rig_t g;
    rig_new(&g, &c);
    g.w.io.live = c_live;
    s_live_n = 0;
    g.card.sd = false;
    bala_recw_open(&g.w);
    for (uint32_t i = 0; i < 160; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
        if (i == 5) bala_recw_service(&g.w);
    }
    bala_recw_close(&g.w);
    s_live[s_live_n] = '\0';
    CHECK(strstr(s_live, "# end rows=156 drops=4\n") != NULL);
    CHECK(logged(&g.card, "bala: rec - closed rows=156 drops=4"));
    rig_free(&g);

    rig_new(&g, &c);
    g.card.sd = false;
    bala_recw_open(&g.w);
    for (uint32_t i = 0; i < 3 * g.ring.cap; i++) {
        bala_rec_sample_t s = sample(i);
        bala_ring_push(&g.ring, &s);
    }
    bala_recw_close(&g.w);
    char want[64];
    snprintf(want, sizeof(want), "drops=%u", 2 * g.ring.cap);
    CHECK(logged_prefix(&g.card, "bala: rec - closed") && strstr(g.card.log[g.card.nlog - 1], want));
    rig_free(&g);
}

int main(void)
{
    test_a_mkdir_the_card_does_not_keep_is_a_failure();
    test_a_mid_run_write_failure_keeps_the_live_stream_whole();
    test_drops_are_reported_when_there_is_no_file();
    test_a_missing_directory_is_created();
    test_the_live_sink_is_fed_when_the_card_is_not();
    test_ring_never_blocks_and_counts_drops();
    test_the_pool_bound_holds_for_every_rate_and_buffer();
    test_golden_file();
    test_the_file_is_put_on_the_card_once_per_second_of_data();
    test_a_sync_puts_the_pending_rows_on_the_card();
    test_a_sync_with_no_card_or_no_reopen_hook_is_harmless();
    test_closing_after_a_timed_run_keeps_every_row();
    test_the_header_carries_what_the_launch_said_about_the_conf();
    test_a_failed_reopen_fails_the_recording_and_closes_nothing_twice();
    test_ten_thousand_rows_in_order_with_no_drops();
    test_the_live_sink_gets_the_bytes_the_file_gets_in_small_pieces();
    test_a_slow_interface_loop_still_drops_nothing();
    test_the_live_file_restarts_on_a_row();
    test_a_stalled_writer_never_blocks_the_loop();
    test_the_recording_splits_by_size_and_keeps_its_header();
    test_the_next_free_run_number_is_taken();
    test_no_card_skips_and_writes_nothing();
    test_failures_are_logged_with_their_step_and_errno();
    return t_report("test_bala_rec");
}
