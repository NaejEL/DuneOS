/*
 * test_nfc_file — sdk/nfc/nfc_file.c against the tracked fixtures.
 *
 * Round-trips every fixture byte for byte, refuses the malformed ones, and
 * cuts mf_classic_1k.nfc at every offset into an exact-size heap block so
 * that AddressSanitizer sees any read past the end.
 */

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_file.h"
#include "tassert.h"

#define FIX "fixtures/nfc/"

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", path); exit(2); }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)n + 1);
    if (fread(b, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *len = (size_t)n;
    return b;
}

typedef struct {
    char  *buf;
    size_t len, cap, max_chunk;
} sink_t;

static int sink_write(void *ctx, const char *s, size_t n)
{
    sink_t *k = ctx;
    if (n > k->max_chunk) k->max_chunk = n;
    if (k->len + n > k->cap) {
        k->cap = (k->len + n) * 2;
        k->buf = realloc(k->buf, k->cap);
    }
    memcpy(k->buf + k->len, s, n);
    k->len += n;
    return 0;
}

static nfc_dev_t s_dev;

static void roundtrip(const char *name)
{
    char path[128];
    snprintf(path, sizeof(path), FIX "%s", name);
    size_t n;
    char *text = slurp(path, &n);

    CHECK_INT(nfc_file_parse(text, n, &s_dev), 0);
    sink_t k = { 0 };
    CHECK_INT(nfc_file_serialize(&s_dev, sink_write, &k), 0);
    if (k.len != n || memcmp(k.buf, text, n) != 0) {
        t_run++;
        t_fail++;
        fprintf(stderr, "  FAIL %s: output differs from the fixture (%zu vs %zu bytes)\n",
                name, k.len, n);
    } else {
        t_run++;
    }
    CHECK(k.len > 40 && memcmp(k.buf, "Filetype: Flipper NFC device\nVersion: 4\n", 38) == 0);
    CHECK(strstr(k.buf, "\nDevice type: ") != NULL);
    CHECK(strstr(k.buf, "\nUID: ") != NULL);
    CHECK(strstr(k.buf, "\nATQA: ") != NULL);
    CHECK(strstr(k.buf, "\nSAK: ") != NULL);
    CHECK(k.max_chunk <= NFC_FILE_CHUNK_MAX);
    free(k.buf);
    free(text);
}

static void test_roundtrips(void)
{
    roundtrip("ntag215.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_NTAG215);
    CHECK_INT(s_dev.u.ul.pages_total, 135);
    CHECK_INT(s_dev.u.ul.pages_read, 135);
    CHECK(s_dev.has_sig && s_dev.has_version);
    CHECK_INT(s_dev.u.ul.counter[2], 7);

    roundtrip("ntag213_pwd_partial.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_NTAG213);
    CHECK(s_dev.u.ul.pages_read < s_dev.u.ul.pages_total);
    CHECK_INT(s_dev.u.ul.failed_auth, 1);

    roundtrip("ultralight.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_UL);
    CHECK(!s_dev.has_sig && !s_dev.has_version);

    roundtrip("mf_classic_1k.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_CLASSIC_1K);
    CHECK(nfc_classic_block_known(&s_dev, 0));
    CHECK(!nfc_classic_block_known(&s_dev, 12));
    CHECK(!nfc_classic_byte_known(&s_dev, 15, 0));
    CHECK(nfc_classic_byte_known(&s_dev, 15, 6));
    CHECK(nfc_classic_byte_known(&s_dev, 23, 0));
    CHECK(!nfc_classic_byte_known(&s_dev, 23, 10));

    roundtrip("mf_classic_4k.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_CLASSIC_4K);
    CHECK(nfc_classic_block_known(&s_dev, 255));

    roundtrip("mf_classic_mini.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_CLASSIC_MINI);

    roundtrip("iso14443_4a.nfc");
    CHECK_INT(s_dev.type, NFC_TYPE_ISO4A);
    CHECK_INT(s_dev.ats_len, 6);
    CHECK_INT(s_dev.ats[0], 0x06);
    CHECK_INT(s_dev.atqa, 0x0344);
    CHECK_INT(s_dev.uid_len, 4);
}

static void test_model_size(void)
{
    CHECK(sizeof(nfc_dev_t) <= 6144);
}

/* A fixture with one line changed. */
static int parse_edit(const char *fixture, const char *from, const char *to)
{
    char path[128];
    snprintf(path, sizeof(path), FIX "%s", fixture);
    size_t n;
    char *text = slurp(path, &n);
    text[n] = '\0';
    char *at = strstr(text, from);
    if (!at) { fprintf(stderr, "no '%s' in %s\n", from, fixture); exit(2); }
    size_t fl = strlen(from), tl = strlen(to);
    char *out = malloc(n + tl + 1);
    size_t head = (size_t)(at - text);
    memcpy(out, text, head);
    memcpy(out + head, to, tl);
    memcpy(out + head + tl, at + fl, n - head - fl);
    size_t on = n - fl + tl;
    char *exact = malloc(on ? on : 1);
    memcpy(exact, out, on);
    int rc = nfc_file_parse(exact, on, &s_dev);
    free(exact);
    free(out);
    free(text);
    return rc;
}

static void test_refusals(void)
{
    CHECK_INT(parse_edit("ntag215.nfc", "Filetype: Flipper NFC device", "Filetype: Flipper SubGhz"), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "Filetype: Flipper NFC device\n", ""), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "Version: 4", "Version: 5"), -ENOTSUP);
    CHECK_INT(parse_edit("ntag215.nfc", "Version: 4", "Version: 1"), -ENOTSUP);
    CHECK_INT(parse_edit("ntag215.nfc", "Device type: NTAG215", "Device type: Spaceship"), -ENOTSUP);
    CHECK(parse_edit("mf_classic_1k.nfc", "Block 63:", "Block 64:") < 0);
    CHECK(parse_edit("mf_classic_1k.nfc", "Block 63:", "Block 4000000000000:") < 0);
    CHECK_INT(parse_edit("ntag215.nfc", "Page 5: ", "Page 5: 00 11 22 "), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "Page 5: ", "Page 5: 00 "), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "Page 5: ", "Page 5: ZZ "), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "Page 134:", "Page 135:"), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "UID: 04 A1 B2 C3 D4 E5 F6",
                         "UID: 04 A1 B2 C3 D4 E5 F6 00 11 22 33"), -EINVAL);
    CHECK_INT(parse_edit("ntag215.nfc", "UID: 04 A1 B2 C3 D4 E5 F6", "UID: "), -EINVAL);
    CHECK_INT(parse_edit("mf_classic_1k.nfc", "Block 5: ", "Block 5: ?? ??"), -EINVAL);
}

static void test_accepted_forms(void)
{
    size_t n;
    char *text = slurp(FIX "iso14443_4a.nfc", &n);

    char *bom = malloc(n + 3);
    memcpy(bom, "\xEF\xBB\xBF", 3);
    memcpy(bom + 3, text, n);
    CHECK_INT(nfc_file_parse(bom, n + 3, &s_dev), 0);
    CHECK_INT(s_dev.type, NFC_TYPE_ISO4A);
    free(bom);

    size_t m = 0;
    char *crlf = malloc(n * 2 + 8);
    for (size_t i = 0; i < n; i++) {
        if (text[i] == '\n') crlf[m++] = '\r';
        crlf[m++] = text[i];
    }
    crlf[m++] = '\r';
    crlf[m++] = '\n';
    CHECK_INT(nfc_file_parse(crlf, m, &s_dev), 0);
    CHECK_INT(s_dev.uid_len, 4);
    free(crlf);

    char *blank = malloc(n + 4);
    memcpy(blank, text, n);
    memcpy(blank + n, "\n\n\n", 3);
    CHECK_INT(nfc_file_parse(blank, n + 3, &s_dev), 0);
    free(blank);

    /* Version 3 of the same content maps onto the v4 model. */
    CHECK_INT(parse_edit("ntag215.nfc", "Version: 4", "Version: 3"), 0);
    CHECK_INT(s_dev.u.ul.pages_total, 135);
    CHECK_INT(parse_edit("mf_classic_1k.nfc", "Version: 4", "Version: 2"), 0);
    free(text);

    CHECK(nfc_file_is_name("a.nfc"));
    CHECK(nfc_file_is_name("CARD.NFC"));
    CHECK(!nfc_file_is_name(".nfc"));
    CHECK(!nfc_file_is_name("a.nfcx"));
    CHECK(!nfc_file_is_name("a.sub"));
}

static void test_truncation(void)
{
    size_t n;
    char *text = slurp(FIX "mf_classic_1k.nfc", &n);
    for (size_t cut = 0; cut <= n; cut++) {
        char *exact = malloc(cut ? cut : 1);
        memcpy(exact, text, cut);
        int rc = nfc_file_parse(exact, cut, &s_dev);
        t_run++;
        if (cut == n && rc != 0) { t_fail++; fprintf(stderr, "  FAIL full file rc=%d\n", rc); }
        if (cut < 100 && rc == 0) { t_fail++; fprintf(stderr, "  FAIL cut %zu accepted\n", cut); }
        free(exact);
    }
    free(text);
}

static void test_streaming_matches_whole(void)
{
    size_t n;
    char *text = slurp(FIX "mf_classic_4k.nfc", &n);
    nfc_dev_t *whole = malloc(sizeof(*whole));
    CHECK_INT(nfc_file_parse(text, n, whole), 0);

    nfc_file_parser_t *p = malloc(sizeof(*p));
    nfc_dev_t *piece = malloc(sizeof(*piece));
    nfc_file_parser_init(p, piece);
    for (size_t i = 0; i < n; i += 7)
        CHECK_INT(nfc_file_parser_feed(p, text + i, n - i < 7 ? n - i : 7), 0);
    CHECK_INT(nfc_file_parser_end(p), 0);
    CHECK(memcmp(whole->u.cl.data, piece->u.cl.data, sizeof(whole->u.cl.data)) == 0);
    CHECK_INT(p->version, 4);
    free(p);
    free(piece);
    free(whole);
    free(text);
}

int main(void)
{
    test_roundtrips();
    test_model_size();
    test_refusals();
    test_accepted_forms();
    test_truncation();
    test_streaming_matches_whole();
    return t_report("test_nfc_file");
}
