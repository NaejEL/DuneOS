/*
 * SERIAL-RX-01 AC1/AC2: the shipped receiver (lib/xymodem) against a simulated sender on a
 * simulated line, writing real files through the shipped POSIX file side. The simulated
 * clock advances only when the receiver waits, so silence is measured, not slept.
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "duneos/xym_posix.h"
#include "duneos/xymodem.h"
#include "tassert.h"

#define SOH 0x01
#define STX 0x02
#define EOT 0x04
#define ACK 0x06
#define NAK 0x15
#define CAN 0x18
#define SUB 0x1A

typedef enum { M_FLIP, M_DROP, M_INSERT, M_SET } mkind_t;
typedef struct { long at; mkind_t kind; uint8_t val; } mut_t;

typedef enum { ST_START, ST_HDR, ST_WAIT_C, ST_DATA, ST_EOT, ST_NEXT, ST_END, ST_DONE } sstate_t;

typedef struct {
    const char *name;
    const uint8_t *data;
    size_t len;
} sfile_t;

typedef struct {
    int      ymodem, blk1024, nak_only, scripted;
    sfile_t  files[4];
    int      nfiles, fi;
    mut_t    muts[8];
    int      nmuts;
    int      drop_ack;          /* the nth ACK the receiver sends never arrives */
    int      mute_at_block;     /* after this data block the sender says nothing more */
    int      can_at_block;      /* this data block is replaced by CAN CAN */
    int      corrupt_data;      /* every data block is sent with one bad byte */
    int      mute_from_start;
    long     noise_bytes;       /* junk handed out */
    int      noise;             /* the line never goes quiet: junk bytes that start no block */

    sstate_t st;
    int      crc, mute, blocks, acks;
    size_t   off;
    uint8_t  seq;
    uint8_t  last[1040];
    int      last_len;
    long     out_idx;
    uint8_t  q[16384];
    size_t   qh, qt;
    uint32_t clock_ms, mute_clock;
    uint8_t  wrote[512];        /* what the receiver sent */
    size_t   nwrote;
    struct { size_t trigger; uint8_t b[400]; int n; int done; } chunk[4];   /* scripted mode */
    int      nchunk;
} sim_t;

static void qput(sim_t *s, uint8_t b) { s->q[s->qt++ % sizeof(s->q)] = b; }

static void emit_byte(sim_t *s, uint8_t b)
{
    long idx = s->out_idx++;
    for (int i = 0; i < s->nmuts; i++) {
        if (s->muts[i].at != idx) continue;
        switch (s->muts[i].kind) {
        case M_DROP:   return;
        case M_FLIP:   b ^= s->muts[i].val; break;
        case M_SET:    b = s->muts[i].val; break;
        case M_INSERT: qput(s, s->muts[i].val); break;
        }
    }
    qput(s, b);
}

static void emit(sim_t *s, const uint8_t *p, int n)
{
    for (int i = 0; i < n; i++) emit_byte(s, p[i]);
}

static void build_block(sim_t *s, int stx, uint8_t seq, const uint8_t *d, int n)
{
    int i = 0;
    s->last[i++] = stx ? STX : SOH;
    s->last[i++] = seq;
    s->last[i++] = (uint8_t)~seq;
    memcpy(s->last + i, d, (size_t)n);
    i += n;
    if (s->crc) {
        uint16_t c = xym_crc16(d, (size_t)n);
        s->last[i++] = (uint8_t)(c >> 8);
        s->last[i++] = (uint8_t)c;
    } else {
        uint8_t sum = 0;
        for (int k = 0; k < n; k++) sum = (uint8_t)(sum + d[k]);
        s->last[i++] = sum;
    }
    s->last_len = i;
}

static void send_header(sim_t *s, int empty)
{
    uint8_t h[1024];
    memset(h, 0, sizeof(h));
    int n = 128;
    if (!empty) {
        const sfile_t *f = &s->files[s->fi];
        int w = snprintf((char *)h, sizeof(h), "%s", f->name);
        snprintf((char *)h + w + 1, sizeof(h) - (size_t)w - 1, "%zu 0 0", f->len);
        if (w + 20 > 128) n = 1024;
    }
    s->crc = 1;
    build_block(s, n == 1024, 0, h, n);
    emit(s, s->last, s->last_len);
}

static void send_data(sim_t *s)
{
    const sfile_t *f = &s->files[s->fi];
    int n = s->blk1024 ? 1024 : 128;
    uint8_t d[1024];
    memset(d, s->ymodem ? 0 : SUB, sizeof(d));
    size_t take = f->len - s->off < (size_t)n ? f->len - s->off : (size_t)n;
    memcpy(d, f->data + s->off, take);
    s->off += take;
    build_block(s, s->blk1024, s->seq, d, n);
    s->blocks++;
    if (s->can_at_block == s->blocks) {
        for (int i = 0; i < 2; i++) qput(s, CAN);
        s->mute = 1;
        return;
    }
    if (s->corrupt_data) s->last[10] ^= 0x01;
    emit(s, s->last, s->last_len);
    if (s->mute_at_block == s->blocks) { s->mute = 1; s->mute_clock = s->clock_ms; }
}

static void send_eot(sim_t *s)
{
    uint8_t e = EOT;
    s->last[0] = EOT;
    s->last_len = 1;
    emit(s, &e, 1);
}

static void start_data(sim_t *s)
{
    s->off = 0;
    s->seq = 1;
    if (s->files[s->fi].len == 0) { send_eot(s); s->st = ST_EOT; return; }
    send_data(s);
    s->st = ST_DATA;
}

static void on_rx(sim_t *s, uint8_t b)
{
    if (b == ACK && ++s->acks == s->drop_ack) return;
    if (s->scripted) {
        for (int i = 0; i < s->nchunk; i++) {
            if (s->chunk[i].done || s->chunk[i].trigger > s->nwrote) continue;
            s->chunk[i].done = 1;
            emit(s, s->chunk[i].b, s->chunk[i].n);
        }
        return;
    }
    if (s->mute) return;
    switch (s->st) {
    case ST_START:
        if (b == 'C' && !s->nak_only) s->crc = 1;
        else if (b == NAK) s->crc = 0;
        else return;
        if (s->ymodem) { send_header(s, 0); s->st = ST_HDR; }
        else start_data(s);
        break;
    case ST_HDR:
        if (b == ACK) s->st = ST_WAIT_C;
        else if (b == NAK || b == 'C') emit(s, s->last, s->last_len);
        break;
    case ST_WAIT_C:
        if (b == 'C') start_data(s);
        break;
    case ST_DATA:
        if (b == ACK) {
            s->seq++;
            if (s->off < s->files[s->fi].len) send_data(s);
            else { send_eot(s); s->st = ST_EOT; }
        } else if (b == NAK || b == 'C') {
            emit(s, s->last, s->last_len);
        }
        break;
    case ST_EOT:
        if (b == NAK || b == 'C') { emit(s, s->last, s->last_len); }
        else if (b == ACK) s->st = s->ymodem ? ST_NEXT : ST_DONE;
        break;
    case ST_NEXT:
        if (b != 'C') break;
        if (++s->fi < s->nfiles) { send_header(s, 0); s->st = ST_HDR; }
        else { send_header(s, 1); s->st = ST_END; }
        break;
    case ST_END:
        if (b == ACK) s->st = ST_DONE;
        else if (b == NAK || b == 'C') emit(s, s->last, s->last_len);
        break;
    case ST_DONE:
        break;
    }
}

static int sim_read(void *ctx, uint8_t *buf, int n, uint32_t timeout_ms)
{
    sim_t *s = ctx;
    if (s->qh == s->qt && s->noise && n > 0) {
        memset(buf, 0x55, (size_t)n);
        s->noise_bytes += n;
        return n;
    }
    if (s->qh == s->qt) {
        s->clock_ms += timeout_ms;
        return 0;
    }
    int k = 0;
    while (k < n && s->qh != s->qt) buf[k++] = s->q[s->qh++ % sizeof(s->q)];
    return k;
}

static int sim_write(void *ctx, const uint8_t *buf, int n)
{
    sim_t *s = ctx;
    for (int i = 0; i < n; i++) {
        if (s->nwrote < sizeof(s->wrote)) s->wrote[s->nwrote++] = buf[i];
        on_rx(s, buf[i]);
    }
    return n;
}

/* ----- the sandbox -------------------------------------------------------- */

static char g_dir[256];

static int rm_cb(const char *p, const struct stat *sb, int flag, struct FTW *ftw)
{
    (void)sb; (void)flag; (void)ftw;
    return remove(p);
}

static void sandbox_new(void)
{
    snprintf(g_dir, sizeof(g_dir), "%s/xym.XXXXXX", getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp");
    if (!mkdtemp(g_dir)) { perror("mkdtemp"); exit(2); }
}

static void sandbox_drop(void) { nftw(g_dir, rm_cb, 16, FTW_DEPTH | FTW_PHYS); }

static int slurp(const char *rel, uint8_t *out, size_t cap, size_t *n)
{
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", g_dir, rel);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t r = read(fd, out, cap);
    close(fd);
    *n = r < 0 ? 0 : (size_t)r;
    return 0;
}

static int has_part_files(const char *dir)
{
    DIR *d = opendir(dir);
    if (!d) return 0;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) found |= has_part_files(p);
        else if (strstr(e->d_name, ".part")) found = 1;
    }
    closedir(d);
    return found;
}

static void put_file(const char *rel, const char *text)
{
    char p[512];
    snprintf(p, sizeof(p), "%s/%s", g_dir, rel);
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) { if (write(fd, text, strlen(text)) < 0) { /* the test then fails on content */ } close(fd); }
}

static void fill(uint8_t *b, size_t n, int seed, int tail_sub)
{
    for (size_t i = 0; i < n; i++) b[i] = (uint8_t)((i * 131 + (size_t)seed * 17 + (i >> 8) * 5) ^ 0x5A);
    if (n && !tail_sub && b[n - 1] == SUB) b[n - 1] = 0x1B;
    if (tail_sub)
        for (size_t i = n > 5 ? n - 5 : 0; i < n; i++) b[i] = SUB;
}

static xym_status_t run_x(sim_t *s, xym_posix_t *px, const char *rel)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    xym_line_t l = { s, sim_read, sim_write };
    xym_file_t f = xym_posix_file(px);
    return xym_recv_xmodem(&l, &f, path);
}

static xym_status_t run_b(sim_t *s, xym_posix_t *px, int *files)
{
    xym_line_t l = { s, sim_read, sim_write };
    xym_file_t f = xym_posix_file(px);
    return xym_recv_batch(&l, &f, files);
}

static uint8_t g_data[8192], g_got[8192];

/* ----- AC1: exact bytes ---------------------------------------------------- */

static const size_t k_sizes[] = { 0, 1, 127, 128, 129, 1023, 1024, 1025, 2000 };
#define NSIZES (sizeof(k_sizes) / sizeof(k_sizes[0]))

static void xmodem_case(size_t len, int blk1024, int nak_only, const mut_t *muts, int nmuts, int expect_ok)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    fill(g_data, len, (int)len, 0);
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "x", g_data, len };
    s->blk1024 = blk1024;
    s->nak_only = nak_only;
    for (int i = 0; i < nmuts; i++) s->muts[s->nmuts++] = muts[i];
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    xym_status_t st = run_x(s, &px, "out.bin");
    size_t n = 0;
    int have = slurp("out.bin", g_got, sizeof(g_got), &n) == 0;
    size_t blk = blk1024 ? 1024 : 128;
    size_t pad = len ? (blk - len % blk) % blk : 0;
    size_t want = len + (pad < 3 ? pad : 0);   /* one or two SUB of a short last block stay: BusyBox's rule */
    if (expect_ok) {
        CHECK_INT(st, XYM_OK);
        int same = have && n == want && memcmp(g_got, g_data, len) == 0;
        for (size_t i = len; same && i < want; i++) same = g_got[i] == SUB;
        CHECK(same);
        if (!same)
            fprintf(stderr, "    xmodem len=%zu blk1024=%d nak=%d got %zu mut0=%ld/%d\n", len, blk1024,
                    nak_only, n, nmuts ? muts[0].at : -1L, nmuts ? (int)muts[0].kind : -1);
    }
    CHECK(!has_part_files(g_dir));
    free(s);
    sandbox_drop();
}

static void test_xmodem_sizes(void)
{
    for (size_t i = 0; i < NSIZES; i++) {
        xmodem_case(k_sizes[i], 0, 0, NULL, 0, 1);
        xmodem_case(k_sizes[i], 1, 0, NULL, 0, 1);
        xmodem_case(k_sizes[i], 0, 1, NULL, 0, 1);
    }
}

static void test_xmodem_line_faults(void)
{
    mut_t flip[]   = { { 40, M_FLIP, 0x01 } };
    mut_t lost[]   = { { 200, M_DROP, 0 } };
    mut_t insert[] = { { 300, M_INSERT, 0x77 } };
    mut_t header[] = { { 0, M_SET, EOT } };
    mut_t false_eot[] = { { 133, M_SET, EOT } };   /* the header byte of block 2 turns into an EOT */
    mut_t many[]   = { { 10, M_FLIP, 0x80 }, { 500, M_DROP, 0 }, { 900, M_INSERT, 0x01 }, { 1500, M_FLIP, 0x20 } };
    xmodem_case(1025, 0, 0, flip, 1, 1);
    xmodem_case(1025, 0, 0, lost, 1, 1);
    xmodem_case(1025, 0, 0, insert, 1, 1);
    xmodem_case(1025, 1, 0, flip, 1, 1);
    xmodem_case(1025, 1, 0, lost, 1, 1);
    xmodem_case(1025, 0, 0, header, 1, 1);
    xmodem_case(1025, 0, 0, false_eot, 1, 1);
    xmodem_case(2000, 0, 0, many, 4, 1);
    xmodem_case(2000, 0, 1, many, 4, 1);
}

static void test_xmodem_lost_ack_and_wrap(void)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    fill(g_data, 300, 3, 0);
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "x", g_data, 300 };
    s->drop_ack = 2;
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    CHECK_INT(run_x(s, &px, "o"), XYM_OK);
    size_t n = 0;
    CHECK(slurp("o", g_got, sizeof(g_got), &n) == 0 && n == 300 && memcmp(g_got, g_data, 300) == 0);
    free(s);
    sandbox_drop();

    /* 300 blocks of 128: the number wraps past 255, and the data is still exact. */
    size_t big = 300 * 128 - 5;
    uint8_t *src = malloc(big), *got = malloc(big + 1);
    fill(src, big, 9, 0);
    sandbox_new();
    s = calloc(1, sizeof(*s));
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "x", src, big };
    xym_posix_init(&px, NULL, 1);
    CHECK_INT(run_x(s, &px, "big"), XYM_OK);
    CHECK(slurp("big", got, big + 1, &n) == 0 && n == big && memcmp(got, src, big) == 0);
    free(s);
    free(src);
    free(got);
    sandbox_drop();
}

/* Bytes the sender releases once the receiver has written `trigger` bytes. */
static void script_add(sim_t *s, size_t trigger, const uint8_t *b, int n)
{
    int i = 0;
    while (i < s->nchunk && s->chunk[i].trigger != trigger) i++;
    if (i == s->nchunk) { s->chunk[i].trigger = trigger; s->nchunk++; }
    memcpy(s->chunk[i].b + s->chunk[i].n, b, (size_t)n);
    s->chunk[i].n += n;
}

static void script_block(sim_t *s, size_t trigger, uint8_t seq, const uint8_t *d)
{
    build_block(s, 0, seq, d, 128);
    script_add(s, trigger, s->last, s->last_len);
}

static void test_xmodem_repeated_block(void)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    s->scripted = 1;
    s->crc = 1;
    uint8_t a[128], b[128];
    fill(a, 128, 1, 0);
    fill(b, 128, 2, 0);
    script_block(s, 1, 1, a);
    script_block(s, 1, 1, a);
    script_block(s, 1, 2, b);
    uint8_t e = EOT;
    script_add(s, 4, &e, 1);
    script_add(s, 5, &e, 1);
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    CHECK_INT(run_x(s, &px, "r"), XYM_OK);
    size_t n = 0;
    CHECK(slurp("r", g_got, sizeof(g_got), &n) == 0 && n == 256);
    CHECK(memcmp(g_got, a, 128) == 0 && memcmp(g_got + 128, b, 128) == 0);
    /* 'C', then ACK for block 1, ACK for its repeat, ACK for block 2, NAK for the first EOT, ACK for the second. */
    CHECK_INT(s->nwrote, 6);
    CHECK(s->nwrote == 6 && s->wrote[0] == 'C' && s->wrote[1] == ACK && s->wrote[2] == ACK &&
          s->wrote[3] == ACK && s->wrote[4] == NAK && s->wrote[5] == ACK);
    free(s);
    sandbox_drop();
}

static void test_xmodem_padding_rule(void)
{
    /* BusyBox: three or more trailing SUB of the last block are padding, fewer are data. */
    for (int run = 2; run <= 3; run++) {
        sandbox_new();
        sim_t *s = calloc(1, sizeof(*s));
        uint8_t d[128];
        memset(d, 'a', sizeof(d));
        memset(d + sizeof(d) - (size_t)run, SUB, (size_t)run);
        s->nfiles = 1;
        s->files[0] = (sfile_t){ "x", d, sizeof(d) };
        xym_posix_t px;
        xym_posix_init(&px, NULL, 1);
        CHECK_INT(run_x(s, &px, "p"), XYM_OK);
        size_t n = 0;
        slurp("p", g_got, sizeof(g_got), &n);
        CHECK_INT(n, run == 2 ? 128 : 125);
        free(s);
        sandbox_drop();
    }
}

/* ----- YMODEM batch ---------------------------------------------------------- */

static void ymodem_case(size_t len, int blk1024, const mut_t *muts, int nmuts)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    fill(g_data, len, (int)len + 1, 1);
    s->ymodem = 1;
    s->blk1024 = blk1024;
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "d/e/f.bin", g_data, len };
    for (int i = 0; i < nmuts; i++) s->muts[s->nmuts++] = muts[i];
    xym_posix_t px;
    xym_posix_init(&px, g_dir, 0);
    int files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_OK);
    CHECK_INT(files, 1);
    size_t n = 0;
    int have = slurp("d/e/f.bin", g_got, sizeof(g_got), &n) == 0;
    CHECK(have && n == len && memcmp(g_got, g_data, len) == 0);
    if (!(have && n == len && memcmp(g_got, g_data, len) == 0))
        fprintf(stderr, "    ymodem len=%zu blk1024=%d got %zu\n", len, blk1024, n);
    CHECK(!has_part_files(g_dir));
    free(s);
    sandbox_drop();
}

static void test_ymodem_sizes_and_faults(void)
{
    for (size_t i = 0; i < NSIZES; i++) {
        ymodem_case(k_sizes[i], 0, NULL, 0);
        ymodem_case(k_sizes[i], 1, NULL, 0);
    }
    mut_t flip[] = { { 200, M_FLIP, 0x04 } };
    mut_t lost[] = { { 400, M_DROP, 0 } };
    mut_t ins[]  = { { 700, M_INSERT, 0x55 } };
    mut_t hdr[]  = { { 3, M_FLIP, 0x01 } };
    ymodem_case(2000, 0, flip, 1);
    ymodem_case(2000, 1, lost, 1);
    ymodem_case(2000, 0, ins, 1);
    ymodem_case(300, 0, hdr, 1);
}

static void test_ymodem_batch_and_overwrite(void)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    uint8_t a[300], b[5], c[1500];
    fill(a, sizeof(a), 1, 1);
    fill(b, sizeof(b), 2, 1);
    fill(c, sizeof(c), 3, 1);
    s->ymodem = 1;
    s->nfiles = 3;
    s->files[0] = (sfile_t){ "a.bin", a, sizeof(a) };
    s->files[1] = (sfile_t){ "sub/b.bin", b, sizeof(b) };
    s->files[2] = (sfile_t){ "sub/c.bin", c, sizeof(c) };
    put_file("a.bin", "old");
    xym_posix_t px;
    xym_posix_init(&px, g_dir, 0);
    int files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_ERR_FILE);
    CHECK_INT(files, 0);
    CHECK_INT(px.last_error, -EEXIST);
    size_t n = 0;
    CHECK(slurp("a.bin", g_got, sizeof(g_got), &n) == 0 && n == 3 && memcmp(g_got, "old", 3) == 0);
    CHECK(!has_part_files(g_dir));
    free(s);

    s = calloc(1, sizeof(*s));
    s->ymodem = 1;
    s->nfiles = 3;
    s->files[0] = (sfile_t){ "a.bin", a, sizeof(a) };
    s->files[1] = (sfile_t){ "sub/b.bin", b, sizeof(b) };
    s->files[2] = (sfile_t){ "sub/c.bin", c, sizeof(c) };
    xym_posix_init(&px, g_dir, 1);
    CHECK_INT(run_b(s, &px, &files), XYM_OK);
    CHECK_INT(files, 3);
    CHECK(slurp("a.bin", g_got, sizeof(g_got), &n) == 0 && n == sizeof(a) && memcmp(g_got, a, sizeof(a)) == 0);
    CHECK(slurp("sub/b.bin", g_got, sizeof(g_got), &n) == 0 && n == sizeof(b) && memcmp(g_got, b, sizeof(b)) == 0);
    CHECK(slurp("sub/c.bin", g_got, sizeof(g_got), &n) == 0 && n == sizeof(c) && memcmp(g_got, c, sizeof(c)) == 0);
    CHECK(!has_part_files(g_dir));
    free(s);
    sandbox_drop();
}

static void test_ymodem_refused_names(void)
{
    char longname[200];
    memset(longname, 'n', sizeof(longname) - 1);
    longname[sizeof(longname) - 1] = '\0';
    const char *bad[] = { "/etc/passwd", "../up.bin", "a/../../up.bin", "..", "a/..", longname };
    uint8_t d[10] = { '0', '1', '2', '3', '4', '5', '6', '7', '8', '9' };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        sandbox_new();
        sim_t *s = calloc(1, sizeof(*s));
        s->ymodem = 1;
        s->nfiles = 1;
        s->files[0] = (sfile_t){ bad[i], d, sizeof(d) };
        xym_posix_t px;
        xym_posix_init(&px, g_dir, 1);
        int files = 0;
        CHECK_INT(run_b(s, &px, &files), XYM_ERR_FILE);
        CHECK_INT(files, 0);
        CHECK(!has_part_files(g_dir));
        free(s);
        sandbox_drop();
    }
    CHECK(xym_name_refused("") == 1);
    CHECK(xym_name_refused("ok/..x/y") == 0);
    CHECK(xym_name_refused("a\\b") == 1);
    char edge[XYM_NAME_MAX + 2];
    memset(edge, 'e', sizeof(edge));
    edge[XYM_NAME_MAX] = '\0';
    CHECK(xym_name_refused(edge) == 0);
    edge[XYM_NAME_MAX] = 'e';
    edge[XYM_NAME_MAX + 1] = '\0';
    CHECK(xym_name_refused(edge) == 1);
}

/* ----- AC2: failures leave nothing behind ------------------------------------ */

static int g_fail_after, g_written;
static ssize_t failing_write(int fd, const void *b, size_t n)
{
    if (g_written + (int)n > g_fail_after) { errno = ENOSPC; return -1; }
    g_written += (int)n;
    return write(fd, b, n);
}
static int failing_close(int fd) { close(fd); errno = EIO; return -1; }

static void check_old_kept(const char *rel)
{
    size_t n = 0;
    CHECK(slurp(rel, g_got, sizeof(g_got), &n) == 0 && n == 3 && memcmp(g_got, "old", 3) == 0);
}

static void test_failures_leave_nothing(void)
{
    uint8_t d[3000];
    fill(d, sizeof(d), 5, 0);

    for (int kind = 0; kind < 5; kind++) {
        sandbox_new();
        put_file("f.bin", "old");
        sim_t *s = calloc(1, sizeof(*s));
        s->nfiles = 1;
        s->files[0] = (sfile_t){ "f.bin", d, sizeof(d) };
        xym_posix_t px;
        xym_posix_init(&px, NULL, 1);
        g_written = 0;
        switch (kind) {
        case 0: s->can_at_block = 3; break;
        case 1: s->corrupt_data = 1; break;
        case 2: px.sys_write = failing_write; g_fail_after = 1000; break;
        case 3: px.sys_close = failing_close; break;
        case 4: s->mute_at_block = 3; break;
        }
        xym_status_t st = run_x(s, &px, "f.bin");
        CHECK(st != XYM_OK);
        if (kind == 0) CHECK_INT(st, XYM_ERR_CANCELLED);
        if (kind == 1) CHECK_INT(st, XYM_ERR_ERRORS);
        if (kind == 2) CHECK_INT(st, XYM_ERR_FILE);
        if (kind == 3) CHECK_INT(st, XYM_ERR_FILE);
        if (kind == 4) {
            CHECK_INT(st, XYM_ERR_SILENT);
            CHECK(s->clock_ms - s->mute_clock <= 15000);
        }
        check_old_kept("f.bin");
        CHECK(!has_part_files(g_dir));
        free(s);
        sandbox_drop();
    }

    /* The same failures on a name that did not exist: it stays absent. */
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "new.bin", d, sizeof(d) };
    s->corrupt_data = 1;
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    CHECK(run_x(s, &px, "new.bin") != XYM_OK);
    size_t n;
    CHECK(slurp("new.bin", g_got, sizeof(g_got), &n) != 0);
    CHECK(!has_part_files(g_dir));
    free(s);
    sandbox_drop();
}

static void test_ymodem_failures_leave_nothing(void)
{
    uint8_t d[3000];
    fill(d, sizeof(d), 6, 0);
    for (int kind = 0; kind < 4; kind++) {
        sandbox_new();
        put_file("f.bin", "old");
        sim_t *s = calloc(1, sizeof(*s));
        s->ymodem = 1;
        s->nfiles = 1;
        s->files[0] = (sfile_t){ "f.bin", d, sizeof(d) };
        xym_posix_t px;
        xym_posix_init(&px, g_dir, 1);
        g_written = 0;
        switch (kind) {
        case 0: s->can_at_block = 2; break;
        case 1: px.sys_write = failing_write; g_fail_after = 500; break;
        case 2: px.sys_close = failing_close; break;
        case 3: s->mute_at_block = 2; break;
        }
        int files = 0;
        CHECK(run_b(s, &px, &files) != XYM_OK);
        CHECK_INT(files, 0);
        check_old_kept("f.bin");
        CHECK(!has_part_files(g_dir));
        free(s);
        sandbox_drop();
    }
}

static void test_silence_bounds(void)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    s->mute = 1;
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    CHECK_INT(run_x(s, &px, "z"), XYM_ERR_SILENT);
    CHECK(s->clock_ms <= 100000);
    CHECK(s->clock_ms >= 90000);
    size_t n;
    CHECK(slurp("z", g_got, sizeof(g_got), &n) != 0);
    CHECK(!has_part_files(g_dir));
    free(s);

    s = calloc(1, sizeof(*s));
    s->mute = 1;
    s->ymodem = 1;
    xym_posix_init(&px, g_dir, 0);
    int files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_ERR_SILENT);
    CHECK(s->clock_ms <= 100000);
    free(s);
    sandbox_drop();
}

static int failing_rename(const char *a, const char *b) { (void)a; (void)b; errno = EIO; return -1; }

static void test_part_files_are_never_truncated_and_a_failed_rename_keeps_the_data(void)
{
    uint8_t d[3000];
    fill(d, sizeof(d), 8, 0);
    size_t n;

    /* A <name>.part that is not ours: the open is refused, the file is untouched, the old file stays. */
    sandbox_new();
    put_file("f.bin", "old");
    put_file("f.bin.part", "someone else's");
    sim_t *s = calloc(1, sizeof(*s));
    s->ymodem = 1;
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "f.bin", d, sizeof(d) };
    xym_posix_t px;
    xym_posix_init(&px, g_dir, 1);
    int files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_ERR_FILE);
    CHECK_INT(px.last_error, -EBUSY);
    CHECK(slurp("f.bin.part", g_got, sizeof(g_got), &n) == 0 && n == 14 && memcmp(g_got, "someone else's", 14) == 0);
    check_old_kept("f.bin");
    free(s);
    sandbox_drop();

    /* A rename that fails after the old file went: the received data stays in the .part. */
    sandbox_new();
    put_file("f.bin", "old");
    s = calloc(1, sizeof(*s));
    s->ymodem = 1;
    s->nfiles = 1;
    s->files[0] = (sfile_t){ "f.bin", d, sizeof(d) };
    xym_posix_init(&px, g_dir, 1);
    px.sys_rename = failing_rename;
    files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_ERR_FILE);
    CHECK(px.kept);
    CHECK(slurp("f.bin.part", g_got, sizeof(g_got), &n) == 0 && n == sizeof(d) && memcmp(g_got, d, n) == 0);
    free(s);
    sandbox_drop();
}

static void test_endless_junk_ends_the_transfer(void)
{
    sandbox_new();
    sim_t *s = calloc(1, sizeof(*s));
    s->noise = 1;
    s->mute = 1;
    xym_posix_t px;
    xym_posix_init(&px, NULL, 1);
    CHECK_INT(run_x(s, &px, "z"), XYM_ERR_ERRORS);
    CHECK(s->noise_bytes <= 11L * XYM_JUNK_MAX + 11L * XYM_PURGE_READS * 64);   /* seconds of line time, not minutes */
    free(s);

    s = calloc(1, sizeof(*s));
    s->noise = 1;
    s->mute = 1;
    s->ymodem = 1;
    xym_posix_init(&px, g_dir, 0);
    int files = 0;
    CHECK_INT(run_b(s, &px, &files), XYM_ERR_ERRORS);
    CHECK(!has_part_files(g_dir));
    free(s);
    sandbox_drop();
}

int main(void)
{
    test_xmodem_sizes();
    test_xmodem_line_faults();
    test_xmodem_lost_ack_and_wrap();
    test_xmodem_repeated_block();
    test_xmodem_padding_rule();
    test_ymodem_sizes_and_faults();
    test_ymodem_batch_and_overwrite();
    test_ymodem_refused_names();
    test_failures_leave_nothing();
    test_ymodem_failures_leave_nothing();
    test_silence_bounds();
    test_part_files_are_never_truncated_and_a_failed_rename_keeps_the_data();
    test_endless_junk_ends_the_transfer();
    return t_report("test_xymodem");
}
