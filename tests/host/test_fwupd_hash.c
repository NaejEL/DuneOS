/*
 * tests/host/test_fwupd_hash.c — fwupd's SHA-256 against the FIPS 180-4 vectors, and the
 * streaming pass: the hash is taken again while the image is sent, and a changed image is
 * aborted, never ended.
 */

#include <stdio.h>
#include <string.h>

#include "fwupd_core.h"
#include "sha256.h"
#include "tassert.h"

static void hex_of(const void *d, size_t n, char *hex)
{
    sha256_t s;
    sha256_init(&s);
    sha256_update(&s, d, n);
    sha256_final_hex(&s, hex);
}

static void test_vectors(void)
{
    char h[65];
    hex_of("", 0, h);
    CHECK_STR(h, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    hex_of("abc", 3, h);
    CHECK_STR(h, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    hex_of(two, strlen(two), h);
    CHECK_STR(h, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    static char million[1000000];
    memset(million, 'a', sizeof(million));
    hex_of(million, sizeof(million), h);
    CHECK_STR(h, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

static void test_incremental_equals_whole(void)
{
    static unsigned char buf[5000];
    for (size_t i = 0; i < sizeof(buf); i++) buf[i] = (unsigned char)(i * 7 + 3);
    char whole[65], parts[65];
    hex_of(buf, sizeof(buf), whole);
    sha256_t s;
    sha256_init(&s);
    size_t off = 0, step = 1;
    while (off < sizeof(buf)) {
        size_t n = step < sizeof(buf) - off ? step : sizeof(buf) - off;
        sha256_update(&s, buf + off, n);
        off += n;
        step = step * 3 + 1;
    }
    sha256_final_hex(&s, parts);
    CHECK_STR(parts, whole);
}

typedef struct {
    const unsigned char *image;
    size_t               len, pos;
    size_t               sent;
    int                  begins, ends, activates, aborts;
    int                  fail_write_after;   /* bytes, -1: never */
    int                  fail_end;
    unsigned char        out[8192];
} fake_t;

static ssize_t f_read(void *c, void *b, size_t n)
{
    fake_t *f = c;
    size_t left = f->len - f->pos;
    if (n > left) n = left;
    memcpy(b, f->image + f->pos, n);
    f->pos += n;
    return (ssize_t)n;
}
static int f_begin(void *c, uint32_t size) { (void)size; ((fake_t *)c)->begins++; return 0; }
static ssize_t f_write(void *c, const void *b, size_t n)
{
    fake_t *f = c;
    if (f->fail_write_after >= 0 && f->sent + n > (size_t)f->fail_write_after)
        return -1;
    memcpy(f->out + f->sent, b, n);
    f->sent += n;
    return (ssize_t)n;
}
static int f_end(void *c) { fake_t *f = c; f->ends++; return f->fail_end ? -1 : 0; }
static int f_act(void *c) { ((fake_t *)c)->activates++; return 0; }
static int f_abort(void *c) { ((fake_t *)c)->aborts++; return 0; }

static const fwupd_io_t IO = { f_read, f_begin, f_write, f_end, f_act, f_abort };

static void test_stream(void)
{
    static unsigned char img[4000];
    for (size_t i = 0; i < sizeof(img); i++) img[i] = (unsigned char)(i ^ 0x5a);
    char sha[65], msg[200];
    hex_of(img, sizeof(img), sha);

    fake_t f = { .image = img, .len = sizeof(img), .fail_write_after = -1 };
    CHECK_INT(fwupd_stream(&IO, &f, sizeof(img), sha, msg, sizeof(msg)), FWUPD_OK);
    CHECK_INT(f.begins, 1);
    CHECK_INT(f.ends, 1);
    CHECK_INT(f.activates, 1);
    CHECK_INT(f.aborts, 0);
    CHECK(f.sent == sizeof(img) && memcmp(f.out, img, sizeof(img)) == 0);

    char wrong[65];
    memcpy(wrong, sha, sizeof(wrong));
    wrong[0] = wrong[0] == '0' ? '1' : '0';
    fake_t g = { .image = img, .len = sizeof(img), .fail_write_after = -1 };
    CHECK_INT(fwupd_stream(&IO, &g, sizeof(img), wrong, msg, sizeof(msg)), FWUPD_STREAM_CHANGED);
    CHECK_INT(g.ends, 0);
    CHECK_INT(g.activates, 0);
    CHECK_INT(g.aborts, 1);

    fake_t h = { .image = img, .len = sizeof(img), .fail_write_after = -1 };
    CHECK_INT(fwupd_stream(&IO, &h, sizeof(img) - 10, sha, msg, sizeof(msg)), FWUPD_STREAM_CHANGED);
    CHECK_INT(h.ends, 0);
    CHECK_INT(h.aborts, 1);

    fake_t s = { .image = img, .len = sizeof(img) - 1, .fail_write_after = -1 };
    CHECK_INT(fwupd_stream(&IO, &s, sizeof(img), sha, msg, sizeof(msg)), FWUPD_STREAM_CHANGED);
    CHECK_INT(s.ends, 0);

    fake_t w = { .image = img, .len = sizeof(img), .fail_write_after = 2000 };
    CHECK_INT(fwupd_stream(&IO, &w, sizeof(img), sha, msg, sizeof(msg)), FWUPD_FAILED);
    CHECK_INT(w.ends, 0);
    CHECK_INT(w.aborts, 1);

    fake_t e = { .image = img, .len = sizeof(img), .fail_write_after = -1, .fail_end = 1 };
    CHECK_INT(fwupd_stream(&IO, &e, sizeof(img), sha, msg, sizeof(msg)), FWUPD_FAILED);
    CHECK_INT(e.activates, 0);
    CHECK_INT(e.aborts, 1);
}

int main(void)
{
    test_vectors();
    test_incremental_equals_whole();
    test_stream();
    return t_report("test_fwupd_hash");
}
