/*
 * IR-02, IR-03 — the shipped Flipper `.ir` reader, serializer and editor,
 * compiled from sdk/ir/ir_file.c.
 *
 * Fixtures are hand-written under fixtures/ir/ (each says so on its first
 * comment line); the big library the streaming test needs is generated into a
 * temporary directory at run time. Nothing here reads a generated artefact
 * (LEG-38). The reader must not allocate: malloc, calloc and realloc are
 * wrapped, and a call made while the reader runs fails the test.
 */

#define _GNU_SOURCE
#include "duneos/ir_decode.h"
#include "duneos/ir_file.h"
#include "tassert.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ----- the allocation tripwire ------------------------------------------ */

static int g_no_alloc;

void *__real_malloc(size_t n);
void *__real_calloc(size_t a, size_t b);
void *__real_realloc(void *p, size_t n);

static void tripped(const char *what)
{
    int saved = g_no_alloc;
    g_no_alloc = 0;
    t_run++;
    t_fail++;
    fprintf(stderr, "  FAIL: %s called while the reader runs\n", what);
    g_no_alloc = saved;
}

void *__wrap_malloc(size_t n)             { if (g_no_alloc) tripped("malloc");  return __real_malloc(n); }
void *__wrap_calloc(size_t a, size_t b)   { if (g_no_alloc) tripped("calloc");  return __real_calloc(a, b); }
void *__wrap_realloc(void *p, size_t n)   { if (g_no_alloc) tripped("realloc"); return __real_realloc(p, n); }

/* ----- helpers ----------------------------------------------------------- */

static int fd_read(void *ctx, void *buf, size_t cap)
{
    ssize_t n = read(*(int *)ctx, buf, cap);
    return n < 0 ? -errno : (int)n;
}

static size_t slurp(const char *path, char *out, size_t cap)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return (size_t)-1;
    size_t n = 0;
    ssize_t got;
    while (n < cap && (got = read(fd, out + n, cap - n)) > 0) n += (size_t)got;
    close(fd);
    return n;
}

typedef struct {
    char   *b;
    size_t  n, cap;
} mem_t;

static int mem_write(void *ctx, const void *buf, size_t n)
{
    mem_t *m = ctx;
    if (m->n + n > m->cap) return -ENOSPC;
    memcpy(m->b + m->n, buf, n);
    m->n += n;
    return 0;
}

typedef struct {
    const char *t;
    size_t      n, pos;
} memsrc_t;

static int memsrc_read(void *ctx, void *buf, size_t cap)
{
    memsrc_t *m = ctx;
    size_t k = m->n - m->pos < cap ? m->n - m->pos : cap;
    memcpy(buf, m->t + m->pos, k);
    m->pos += k;
    return (int)k;
}

#define MAXREC 16
typedef struct {
    ir_file_record_t r[MAXREC];
    uint32_t         raw[MAXREC][IR_FILE_RAW_MAX];
    int              n;
    ir_file_kind_t   kind;
    int              rc;
} parsed_t;

static void parse_file(const char *path, size_t bufsize, parsed_t *p)
{
    memset(p, 0, sizeof(*p));
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0);
    if (fd < 0) { p->rc = -ENOENT; return; }
    static char buf[4096];
    static uint32_t rawbuf[IR_FILE_RAW_MAX];
    ir_reader_t rd;
    CHECK_INT(ir_reader_init(&rd, fd_read, &fd, buf, bufsize, rawbuf, IR_FILE_RAW_MAX), 0);
    for (;;) {
        ir_file_record_t rec;
        int rc = ir_reader_next(&rd, &rec);
        if (rc <= 0) { p->rc = rc; break; }
        if (p->n == MAXREC) { p->rc = -E2BIG; break; }
        p->r[p->n] = rec;
        if (rec.raw) {
            memcpy(p->raw[p->n], rec.raw, rec.raw_n * sizeof(uint32_t));
            p->r[p->n].raw = p->raw[p->n];
        }
        p->n++;
    }
    p->kind = ir_reader_kind(&rd);
    close(fd);
}

static void rm_dir(const char *dir)
{
    DIR *d = opendir(dir);
    struct dirent *e;
    while (d && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char p[512];
        snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
        unlink(p);
    }
    if (d) closedir(d);
    rmdir(dir);
}

/* ----- AC6: the fixtures -------------------------------------------------- */

static void check_messy_crlf(const parsed_t *p)
{
    CHECK_INT(p->rc, 0);
    CHECK_INT(p->kind, IR_FILE_KIND_SIGNALS);
    CHECK_INT(p->n, 3);
    if (p->n != 3) return;

    const ir_file_record_t *a = &p->r[0];
    CHECK_STR(a->name, "Power");
    CHECK_INT(a->type, IR_FILE_PARSED);
    CHECK_STR(a->protocol, "NEC");
    CHECK_INT(a->proto, IR_PROTO_NEC);
    CHECK(a->sendable);
    CHECK_INT(a->frame.address, 0x04);
    CHECK_INT(a->frame.command, 0x08);
    CHECK_INT(a->carrier_hz, 38000);
    CHECK_INT(a->duty_pct, 33);

    const ir_file_record_t *b = &p->r[1];
    CHECK_STR(b->name, "Vol_Up");
    CHECK_INT(b->type, IR_FILE_RAW);
    CHECK_INT(b->carrier_hz, 38000);
    CHECK_INT(b->duty_micro, 330000);
    CHECK_INT(b->duty_pct, 33);
    CHECK_INT(b->raw_n, 7);
    CHECK_INT(b->raw_total, 7);
    CHECK(b->sendable);
    static const uint32_t want[] = { 9000, 4500, 560, 560, 560, 1690, 560 };
    for (size_t i = 0; i < 7 && i < b->raw_n; i++) CHECK_INT(b->raw[i], want[i]);

    const ir_file_record_t *c = &p->r[2];
    CHECK_STR(c->name, "Weird");
    CHECK_STR(c->protocol, "Proto9000");
    CHECK_INT(c->proto, IR_PROTO_UNKNOWN);
    CHECK(!c->sendable);
    CHECK_INT(c->frame.address, 0x04030201);
    CHECK_INT(c->frame.command, 0x08070605);
}

static void check_messy_lf(const parsed_t *p)
{
    CHECK_INT(p->rc, 0);
    CHECK_INT(p->kind, IR_FILE_KIND_SIGNALS);
    CHECK_INT(p->n, 3);
    if (p->n != 3) return;

    CHECK_STR(p->r[0].name, "Power");
    CHECK_INT(p->r[0].proto, IR_PROTO_SIRC20);
    CHECK_INT(p->r[0].frame.address, 0x0A41);
    CHECK_INT(p->r[0].frame.command, 0x15);
    CHECK_INT(p->r[0].carrier_hz, 40000);

    CHECK_STR(p->r[1].name, "Raw_Off_Range");
    CHECK_INT(p->r[1].type, IR_FILE_RAW);
    CHECK_INT(p->r[1].carrier_hz, 12345);
    CHECK_INT(p->r[1].duty_micro, 500000);
    CHECK_INT(p->r[1].duty_pct, 50);
    CHECK_INT(p->r[1].raw_n, 3);
    CHECK(!p->r[1].sendable);   /* 12345 Hz is outside 20-60 kHz */

    CHECK_STR(p->r[2].name, "Last");
    CHECK_INT(p->r[2].proto, IR_PROTO_RC6);
    CHECK_INT(p->r[2].frame.command, 0x0C);
    CHECK_INT(p->r[2].carrier_hz, 36000);
}

static void check_library(const parsed_t *p)
{
    CHECK_INT(p->rc, 0);
    CHECK_INT(p->kind, IR_FILE_KIND_LIBRARY);
    CHECK_INT(p->n, 3);
    if (p->n != 3) return;
    CHECK_STR(p->r[0].name, "Power");
    CHECK_INT(p->r[0].proto, IR_PROTO_RC5);
    CHECK_INT(p->r[0].carrier_hz, 36000);
    CHECK_STR(p->r[1].name, "Vol_up");
    CHECK_INT(p->r[1].proto, IR_PROTO_SIRC12);
    CHECK_INT(p->r[1].frame.command, 0x12);
    CHECK_STR(p->r[2].name, "Ch_next");
    CHECK_INT(p->r[2].type, IR_FILE_RAW);
    CHECK_INT(p->r[2].raw_n, 6);
    CHECK(p->r[2].sendable);
}

static void test_fixtures_at_every_buffer_size(void)
{
    static const size_t sizes[] = { 64, 65, 100, 512, 2048 };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        static parsed_t p;
        parse_file("fixtures/ir/messy_crlf_bom.ir", sizes[i], &p);
        check_messy_crlf(&p);
        parse_file("fixtures/ir/messy_lf.ir", sizes[i], &p);
        check_messy_lf(&p);
        parse_file("fixtures/ir/canonical_library.ir", sizes[i], &p);
        check_library(&p);
    }
}

static void test_broken_files(void)
{
    static parsed_t p;
    parse_file("fixtures/ir/broken_no_type.ir", 128, &p);
    CHECK_INT(p.rc, -EINVAL);
    parse_file("fixtures/ir/broken_no_header.ir", 128, &p);
    CHECK_INT(p.rc, -EINVAL);

    char tiny[8];
    ir_reader_t rd;
    int fd = -1;
    CHECK_INT(ir_reader_init(&rd, fd_read, &fd, tiny, sizeof(tiny), NULL, 0), -EINVAL);
    CHECK_INT(ir_reader_init(NULL, fd_read, &fd, tiny, 64, NULL, 0), -EINVAL);
}

/* ----- AC8: parse then serialize is the identity --------------------------- */

/* The canonical fixtures carry one comment line saying they are hand-written;
 * a serializer writes data, not remarks, so the comparison drops it. */
static size_t strip_comments(const char *in, size_t n, char *out)
{
    size_t o = 0, i = 0;
    while (i < n) {
        size_t e = i;
        while (e < n && in[e] != '\n') e++;
        if (e < n) e++;
        bool comment = e - i > 2 && in[i] == '#' && in[i + 1] == ' ';
        if (!comment) { memcpy(out + o, in + i, e - i); o += e - i; }
        i = e;
    }
    return o;
}

static void roundtrip_fixture(const char *path)
{
    static char want_raw[4096], want[4096], got[4096];
    size_t n = slurp(path, want_raw, sizeof(want_raw));
    CHECK(n != (size_t)-1 && n > 0);
    size_t wn = strip_comments(want_raw, n, want);

    static parsed_t p;
    parse_file(path, 100, &p);
    CHECK_INT(p.rc, 0);

    mem_t m = { got, 0, sizeof(got) };
    CHECK_INT(ir_file_write_header(p.kind, mem_write, &m), 0);
    for (int i = 0; i < p.n; i++) CHECK_INT(ir_file_write_record(&p.r[i], mem_write, &m), 0);
    CHECK_INT((int)m.n, (int)wn);
    CHECK(m.n == wn && memcmp(got, want, wn) == 0);
    if (m.n != wn || memcmp(got, want, wn) != 0)
        fprintf(stderr, "---- got\n%.*s\n---- want\n%.*s\n", (int)m.n, got, (int)wn, want);
}

static void test_serializer_is_exact(void)
{
    roundtrip_fixture("fixtures/ir/canonical_signals.ir");
    roundtrip_fixture("fixtures/ir/canonical_library.ir");

    /* The exact text of a parsed record and a raw one. */
    ir_frame_t f = { .proto = IR_PROTO_NEC, .address = 0x04, .command = 0x08 };
    ir_file_record_t r;
    ir_file_record_parsed(&r, "Power", &f);
    char out[256];
    mem_t m = { out, 0, sizeof(out) };
    CHECK_INT(ir_file_write_record(&r, mem_write, &m), 0);
    out[m.n] = '\0';
    CHECK_STR(out, "#\nname: Power\ntype: parsed\nprotocol: NEC\n"
                   "address: 04 00 00 00\ncommand: 08 00 00 00\n");

    static const uint32_t d[] = { 9000, 4500, 560 };
    ir_file_record_raw(&r, "Raw", d, 3, 38000, 330000);
    m.n = 0;
    CHECK_INT(ir_file_write_record(&r, mem_write, &m), 0);
    out[m.n] = '\0';
    CHECK_STR(out, "#\nname: Raw\ntype: raw\nfrequency: 38000\n"
                   "duty_cycle: 0.330000\ndata: 9000 4500 560\n");

    /* A waveform that did not fit is never written short. */
    r.raw_total = 4;
    CHECK_INT(ir_file_write_record(&r, mem_write, &m), -EMSGSIZE);

    m.n = 0;
    CHECK_INT(ir_file_write_header(IR_FILE_KIND_LIBRARY, mem_write, &m), 0);
    out[m.n] = '\0';
    CHECK_STR(out, "Filetype: IR library file\nVersion: 1\n");

    /* A failing sink surfaces its error. */
    mem_t tiny = { out, 0, 5 };
    CHECK_INT(ir_file_write_header(IR_FILE_KIND_SIGNALS, mem_write, &tiny), -ENOSPC);
}

/* ----- AC9: record round trips ---------------------------------------------- */

static void test_record_roundtrip_every_protocol(void)
{
    for (int p = IR_PROTO_NEC; p < IR_PROTO_COUNT; p++) {
        ir_frame_t f = { .proto = (ir_proto_t)p };
        unsigned ab = ir_proto_address_bits((ir_proto_t)p);
        unsigned cb = ir_proto_command_bits((ir_proto_t)p);
        f.address = ab >= 32 ? 0xFFFFFFFFu : (1u << ab) - 1u;
        f.command = cb >= 32 ? 0xFFFFFFFFu : (1u << cb) - 1u;

        ir_file_record_t in, out;
        ir_file_record_parsed(&in, "Btn", &f);
        static char text[512];
        mem_t m = { text, 0, sizeof(text) };
        CHECK_INT(ir_file_write_header(IR_FILE_KIND_SIGNALS, mem_write, &m), 0);
        CHECK_INT(ir_file_write_record(&in, mem_write, &m), 0);

        memsrc_t src = { text, m.n, 0 };
        char buf[64];
        ir_reader_t r;
        CHECK_INT(ir_reader_init(&r, memsrc_read, &src, buf, sizeof(buf), NULL, 0), 0);
        CHECK_INT(ir_reader_next(&r, &out), 1);
        CHECK_STR(out.name, "Btn");
        CHECK_INT(out.type, IR_FILE_PARSED);
        CHECK_STR(out.protocol, ir_proto_name((ir_proto_t)p));
        CHECK_INT(out.proto, p);
        CHECK_INT(out.frame.proto, p);
        CHECK_INT(out.frame.address, f.address);
        CHECK_INT(out.frame.command, f.command);
        CHECK_INT(out.carrier_hz, ir_proto_carrier_hz((ir_proto_t)p));
        CHECK(out.sendable);
        CHECK_INT(ir_reader_next(&r, &out), 0);
    }
}

static void test_raw_1024_roundtrip(void)
{
    static uint32_t d[IR_FILE_RAW_MAX], back[IR_FILE_RAW_MAX];
    for (size_t i = 0; i < IR_FILE_RAW_MAX; i++) d[i] = 100 + (uint32_t)(i * 37 % 4000);
    ir_file_record_t in, out;
    ir_file_record_raw(&in, "Big", d, IR_FILE_RAW_MAX, 36000, 250000);

    static char text[16384];
    mem_t m = { text, 0, sizeof(text) };
    CHECK_INT(ir_file_write_header(IR_FILE_KIND_SIGNALS, mem_write, &m), 0);
    CHECK_INT(ir_file_write_record(&in, mem_write, &m), 0);
    CHECK(strstr(text, "duty_cycle: 0.250000\n") != NULL);
    CHECK(m.n > 4096);   /* the data line is longer than the read buffer */

    memsrc_t src = { text, m.n, 0 };
    char buf[256];
    ir_reader_t r;
    CHECK_INT(ir_reader_init(&r, memsrc_read, &src, buf, sizeof(buf), back, IR_FILE_RAW_MAX), 0);
    CHECK_INT(ir_reader_next(&r, &out), 1);
    CHECK_INT(out.raw_n, IR_FILE_RAW_MAX);
    CHECK_INT(out.raw_total, IR_FILE_RAW_MAX);
    CHECK_INT(out.carrier_hz, 36000);
    CHECK_INT(out.duty_micro, 250000);
    CHECK(out.sendable);
    CHECK(memcmp(out.raw, d, sizeof(d)) == 0);

    /* One duration too many for the array: kept short, counted, unsendable,
     * and never serialized short. */
    src.pos = 0;
    static uint32_t small[IR_FILE_RAW_MAX - 1];
    CHECK_INT(ir_reader_init(&r, memsrc_read, &src, buf, sizeof(buf), small, IR_FILE_RAW_MAX - 1), 0);
    CHECK_INT(ir_reader_next(&r, &out), 1);
    CHECK_INT(out.raw_n, IR_FILE_RAW_MAX - 1);
    CHECK_INT(out.raw_total, IR_FILE_RAW_MAX);
    CHECK(!out.sendable);
    CHECK_INT(ir_file_write_record(&out, mem_write, &m), -EMSGSIZE);
}

/* ----- AC7: streaming, no allocation ---------------------------------------- */

static void test_big_library_streams_without_allocating(void)
{
    char dir[] = "ir_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char path[64];
    snprintf(path, sizeof(path), "%s/big.ir", dir);

    enum { RECORDS = 3600 };
    FILE *fp = fopen(path, "w");
    CHECK(fp != NULL);
    fputs("Filetype: IR library file\nVersion: 1\n", fp);
    for (int i = 0; i < RECORDS; i++) {
        fprintf(fp, "#\nname: Btn_%d\n", i);
        if (i == 1000) {
            fputs("type: raw\nfrequency: 38000\nduty_cycle: 0.330000\ndata:", fp);
            for (int k = 0; k < 1024; k++) fprintf(fp, " %d", 200 + k);
            fputs("\n", fp);
        } else if (i % 2) {
            fprintf(fp, "type: parsed\nprotocol: NECext\naddress: %02X %02X 00 00\n"
                        "command: %02X %02X 00 00\n", i & 255, (i >> 8) & 255,
                    (i * 7) & 255, (i * 3) & 255);
        } else {
            fputs("type: raw\nfrequency: 38000\nduty_cycle: 0.330000\n"
                  "data: 9000 4500 560 560 560 1690 560 560 560 1690 560 560\n", fp);
        }
    }
    fclose(fp);
    struct stat st;
    CHECK_INT(stat(path, &st), 0);
    CHECK(st.st_size >= 300 * 1024);

    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0);
    static char buf[2048];
    static uint32_t raw[IR_FILE_RAW_MAX];
    ir_reader_t rd;
    CHECK_INT(ir_reader_init(&rd, fd_read, &fd, buf, sizeof(buf), raw, IR_FILE_RAW_MAX), 0);

    int count = 0, big_ok = 0, bad_name = 0;
    g_no_alloc = 1;
    for (;;) {
        ir_file_record_t rec;
        int rc = ir_reader_next(&rd, &rec);
        if (rc <= 0) { CHECK_INT(rc, 0); break; }
        char want[IR_FILE_NAME_MAX];
        snprintf(want, sizeof(want), "Btn_%d", count);
        if (strcmp(rec.name, want) != 0) bad_name++;
        if (count == 1000 && rec.raw_n == 1024 && rec.raw[0] == 200 && rec.raw[1023] == 1223)
            big_ok = 1;
        count++;
    }
    g_no_alloc = 0;
    close(fd);
    CHECK_INT(count, RECORDS);
    CHECK_INT(bad_name, 0);
    CHECK(big_ok);

    rm_dir(dir);
}

/* ----- names ------------------------------------------------------------------ */

static void test_sanitize_name(void)
{
    char out[IR_FILE_NAME_MAX];
    CHECK_INT(ir_file_sanitize_name(out, sizeof(out), "Vol up!"), 6);
    CHECK_STR(out, "Vol_up");
    CHECK_INT(ir_file_sanitize_name(out, sizeof(out), "a-b_C9"), 6);
    CHECK_STR(out, "a-b_C9");
    CHECK_INT(ir_file_sanitize_name(out, sizeof(out), "\xC3\xA9/.:"), 0);
    CHECK_STR(out, "");
    const char *long_name = "0123456789012345678901234567890123456789";
    CHECK_INT(ir_file_sanitize_name(out, sizeof(out), long_name), 31);
    char small[4];
    CHECK_INT(ir_file_sanitize_name(small, sizeof(small), "abcdef"), 3);
    CHECK_STR(small, "abc");
}

/* ----- AC10: editing on a real directory, with faults ----------------------- */

typedef struct {
    int ops, fail_at;       /* a mutating call numbered fail_at fails */
    bool failed;
} fs_state_t;

static bool hit(fs_state_t *s)
{
    s->ops++;
    if (s->fail_at && s->ops == s->fail_at) { s->failed = true; return true; }
    return false;
}

static int px_open_read(void *c, const char *p) { (void)c; int fd = open(p, O_RDONLY); return fd < 0 ? -errno : fd; }
static int px_open_write(void *c, const char *p)
{
    if (hit(c)) return -EIO;
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    return fd < 0 ? -errno : fd;
}
static int px_read(void *c, int h, void *b, size_t n) { (void)c; ssize_t k = read(h, b, n); return k < 0 ? -errno : (int)k; }
static int px_write(void *c, int h, const void *b, size_t n)
{
    if (hit(c)) return -EIO;
    return write(h, b, n) == (ssize_t)n ? 0 : -EIO;
}
static int px_sync(void *c, int h) { if (hit(c)) return -EIO; return fsync(h) < 0 ? -errno : 0; }
static int px_close(void *c, int h) { (void)c; return close(h) < 0 ? -errno : 0; }
static int px_unlink(void *c, const char *p) { if (hit(c)) return -EIO; return unlink(p) < 0 ? -errno : 0; }
static int px_rename(void *c, const char *a, const char *b) { if (hit(c)) return -EIO; return rename(a, b) < 0 ? -errno : 0; }

#define HDR "Filetype: IR signals file\nVersion: 1\n"
#define CMT "# Hand-written for the DuneOS host tests; not taken from Flipper-IRDB or flipperzero-firmware.\n"
#define R_POWER "#\nname: Power\ntype: parsed\nprotocol: NEC\naddress: 04 00 00 00\ncommand: 08 00 00 00\n"
#define R_ODD(n) "#\nname: " n "\ntype: parsed\nprotocol: Proto9000\naddress: 01 02 03 04\n" \
                 "command: 05 06 07 08\nextra_key: kept\n"
#define R_RAW "#\nname: Learned\ntype: raw\nfrequency: 36000\nduty_cycle: 0.250000\n" \
              "data: 9000 4500 560 560 560 1690 560\n"
#define R_VOL "#\nname: Vol_Up\ntype: parsed\nprotocol: NEC\naddress: 04 00 00 00\ncommand: 1A 00 00 00\n"
#define BASE HDR CMT R_POWER R_ODD("Odd") R_RAW

static char g_dir[32];

static void put_file(const char *path, const char *text)
{
    FILE *fp = fopen(path, "wb");
    fputs(text, fp);
    fclose(fp);
}

static bool file_is(const char *path, const char *want)
{
    static char got[4096];
    size_t n = slurp(path, got, sizeof(got) - 1);
    if (n == (size_t)-1) return false;
    got[n] = '\0';
    return strcmp(got, want) == 0;
}

static bool exists_path(const char *path) { return access(path, F_OK) == 0; }

typedef int (*edit_fn)(const ir_editor_t *, const char *);

static int do_append(const ir_editor_t *ed, const char *p)
{
    ir_frame_t f = { .proto = IR_PROTO_NEC, .address = 4, .command = 0x1A };
    ir_file_record_t r;
    ir_file_record_parsed(&r, "Vol_Up", &f);
    return ir_edit_append(ed, p, &r);
}
static int do_rename(const ir_editor_t *ed, const char *p) { return ir_edit_rename_button(ed, p, "Odd", "Odder"); }
static int do_delete(const ir_editor_t *ed, const char *p) { return ir_edit_delete_button(ed, p, "Odd"); }

/* The edit succeeds with the expected bytes; and whatever single operation
 * fails, the file is either the original or the expected result once the next
 * open has recovered it. */
static void edit_with_faults(const char *what, edit_fn fn, const char *base,
                             const char *expected)
{
    char path[64], tmp[72];
    snprintf(path, sizeof(path), "%s/r.ir", g_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    char buf[IR_EDIT_BUF_MIN];

    for (int fail_at = 0; fail_at < 64; fail_at++) {
        put_file(path, base);
        unlink(tmp);
        fs_state_t st = { .fail_at = fail_at };
        ir_fs_t fs = { &st, px_open_read, px_open_write, px_read, px_write, px_sync,
                       px_close, px_unlink, px_rename };
        ir_editor_t ed = { &fs, buf, sizeof(buf) };
        int rc = fn(&ed, path);

        if (!st.failed) {
            CHECK_INT(rc, 0);
            CHECK(file_is(path, expected));
            CHECK(!exists_path(tmp));
            if (!file_is(path, expected)) fprintf(stderr, "    %s: unexpected bytes\n", what);
            if (fail_at > 0) break;   /* every operation was exercised */
            continue;
        }
        CHECK(rc < 0);

        /* The next open: recover, with no fault. */
        fs_state_t calm = { 0 };
        ir_fs_t cfs = fs;
        cfs.ctx = &calm;
        ir_editor_t ced = { &cfs, buf, sizeof(buf) };
        CHECK(ir_edit_recover(&ced, path) >= 0);
        bool original = file_is(path, base), done = file_is(path, expected);
        CHECK(original || done);
        if (!original && !done) fprintf(stderr, "    %s: fault %d left a bad file\n", what, fail_at);
    }
}

static void test_edits(void)
{
    char tmpl[] = "ir_test_XXXXXX";
    CHECK(mkdtemp(tmpl) != NULL);
    strcpy(g_dir, tmpl);

    edit_with_faults("append", do_append, BASE, BASE R_VOL);
    edit_with_faults("rename", do_rename, BASE, HDR CMT R_POWER R_ODD("Odder") R_RAW);
    edit_with_faults("delete", do_delete, BASE, HDR CMT R_POWER R_RAW);

    char path[64], tmp[72], buf[IR_EDIT_BUF_MIN];
    snprintf(path, sizeof(path), "%s/s.ir", g_dir);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    fs_state_t st = { 0 };
    ir_fs_t fs = { &st, px_open_read, px_open_write, px_read, px_write, px_sync,
                   px_close, px_unlink, px_rename };
    ir_editor_t ed = { &fs, buf, sizeof(buf) };

    /* The first and the last record, each deleted: its separator goes with it. */
    put_file(path, BASE);
    CHECK_INT(ir_edit_delete_button(&ed, path, "Power"), 0);
    CHECK(file_is(path, HDR R_ODD("Odd") R_RAW));
    put_file(path, BASE);
    CHECK_INT(ir_edit_delete_button(&ed, path, "Learned"), 0);
    CHECK(file_is(path, HDR CMT R_POWER R_ODD("Odd")));

    /* Not there: -ENOENT, the file untouched, no leftover. */
    put_file(path, BASE);
    CHECK_INT(ir_edit_delete_button(&ed, path, "Nope"), -ENOENT);
    CHECK_INT(ir_edit_rename_button(&ed, path, "Nope", "X"), -ENOENT);
    CHECK(file_is(path, BASE));
    CHECK(!exists_path(tmp));

    /* A remote that does not exist yet is created, header and all. */
    unlink(path);
    CHECK_INT(do_append(&ed, path), 0);
    CHECK(file_is(path, HDR R_VOL));
    /* An append to a file with no final newline starts a fresh line. */
    put_file(path, HDR "#\nname: A\ntype: parsed\nprotocol: NEC\naddress: 01 00 00 00\n"
                   "command: 02 00 00 00");
    CHECK_INT(do_append(&ed, path), 0);
    CHECK(file_is(path, HDR "#\nname: A\ntype: parsed\nprotocol: NEC\naddress: 01 00 00 00\n"
                            "command: 02 00 00 00\n" R_VOL));

    /* CRLF survives a rename. */
    put_file(path, "Filetype: IR signals file\r\nVersion: 1\r\n#\r\nname: Odd\r\n"
                   "type: parsed\r\nprotocol: NEC\r\naddress: 01 00 00 00\r\n"
                   "command: 02 00 00 00\r\n");
    CHECK_INT(do_rename(&ed, path), 0);
    CHECK(file_is(path, "Filetype: IR signals file\r\nVersion: 1\r\n#\r\nname: Odder\r\n"
                        "type: parsed\r\nprotocol: NEC\r\naddress: 01 00 00 00\r\n"
                        "command: 02 00 00 00\r\n"));

    /* A raw record with a data line far longer than any line buffer is copied
     * through whole by an edit of a neighbour. */
    {
        static char big[16384];
        size_t n = (size_t)snprintf(big, sizeof(big), "%s%s", HDR, R_POWER);
        n += (size_t)snprintf(big + n, sizeof(big) - n,
                              "#\nname: Long\ntype: raw\nfrequency: 38000\nduty_cycle: 0.330000\ndata:");
        for (int i = 0; i < 1024; i++) n += (size_t)snprintf(big + n, sizeof(big) - n, " %d", 100 + i);
        n += (size_t)snprintf(big + n, sizeof(big) - n, "\n");
        put_file(path, big);
        CHECK_INT(ir_edit_rename_button(&ed, path, "Power", "Power_On"), 0);
        static char got[16384];
        size_t gn = slurp(path, got, sizeof(got));
        CHECK_INT((int)gn, (int)n + 3);
        CHECK(strstr(got, "name: Power_On\n") != NULL);
        CHECK(strcmp(strstr(got, "#\nname: Long"), strstr(big, "#\nname: Long")) == 0);
    }

    /* Rename and delete of the remote itself. */
    char other[64];
    snprintf(other, sizeof(other), "%s/o.ir", g_dir);
    put_file(path, BASE);
    put_file(other, "x");
    CHECK_INT(ir_edit_rename_remote(&ed, path, other), -EEXIST);
    unlink(other);
    CHECK_INT(ir_edit_rename_remote(&ed, path, other), 0);
    CHECK(!exists_path(path));
    CHECK(file_is(other, BASE));
    CHECK_INT(ir_edit_delete_remote(&ed, other), 0);
    CHECK(!exists_path(other));
    CHECK_INT(ir_edit_delete_remote(&ed, other), -ENOENT);

    /* Recovery: a remote gone between unlink and rename comes back from its
     * whole `.tmp`; a stale `.tmp` beside a present remote is dropped. */
    put_file(tmp, HDR R_VOL);
    unlink(path);
    CHECK_INT(ir_edit_recover(&ed, path), 1);
    CHECK(file_is(path, HDR R_VOL));
    put_file(tmp, "stale");
    CHECK_INT(ir_edit_recover(&ed, path), 0);
    CHECK(!exists_path(tmp));
    CHECK(file_is(path, HDR R_VOL));

    rm_dir(g_dir);
}

int main(void)
{
    test_fixtures_at_every_buffer_size();
    test_broken_files();
    test_serializer_is_exact();
    test_record_roundtrip_every_protocol();
    test_raw_1024_roundtrip();
    test_big_library_streams_without_allocating();
    test_sanitize_name();
    test_edits();
    return t_report("test_ir_file");
}
