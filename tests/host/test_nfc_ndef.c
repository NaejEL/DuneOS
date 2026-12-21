/*
 * test_nfc_ndef — the NDEF TLV and record parser of sdk/nfc/nfc_ndef.c.
 * Every parse runs on an exact-size heap copy so AddressSanitizer would see a
 * read past the end.
 */

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_ndef.h"
#include "tassert.h"

static int parse(const uint8_t *m, size_t n, nfc_ndef_rec_t *r, size_t max)
{
    uint8_t *copy = malloc(n ? n : 1);
    if (n) memcpy(copy, m, n);
    int rc = nfc_ndef_parse(copy, n, r, max);
    free(copy);
    return rc;
}

static int find(const uint8_t *m, size_t n, size_t *off, size_t *len)
{
    uint8_t *copy = malloc(n ? n : 1);
    if (n) memcpy(copy, m, n);
    int rc = nfc_ndef_find(copy, n, off, len);
    free(copy);
    return rc;
}

static void test_uri(void)
{
    static const uint8_t msg[] = { 0xD1, 0x01, 0x0C, 'U', 0x04, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
                                   '.', 'c', 'o', 'm' };
    nfc_ndef_rec_t r[2];
    CHECK_INT(parse(msg, sizeof(msg), r, 2), 1);
    CHECK_INT(r[0].kind, NFC_NDEF_URI);
    CHECK_STR(r[0].text, "https://example.com");
    CHECK_STR(r[0].type, "U");
}

static void test_text(void)
{
    static const uint8_t msg[] = { 0xD1, 0x01, 0x08, 'T', 0x02, 'e', 'n', 'h', 'e', 'l', 'l', 'o' };
    nfc_ndef_rec_t r[1];
    CHECK_INT(parse(msg, sizeof(msg), r, 1), 1);
    CHECK_INT(r[0].kind, NFC_NDEF_TEXT);
    CHECK_STR(r[0].lang, "en");
    CHECK_STR(r[0].text, "hello");
}

static void test_wifi(void)
{
    static const uint8_t pl[] = {
        0x10, 0x0E, 0x00, 0x1E,
          0x10, 0x45, 0x00, 0x04, 'H', 'o', 'm', 'e',
          0x10, 0x03, 0x00, 0x02, 0x00, 0x20,
          0x10, 0x27, 0x00, 0x08, 's', 'e', 'c', 'r', 'e', 't', '1', '2',
          0x10, 0x20, 0x00, 0x00,
    };
    uint8_t msg[8 + 23 + sizeof(pl)];
    size_t k = 0;
    msg[k++] = 0xD2;
    msg[k++] = 23;
    msg[k++] = (uint8_t)sizeof(pl);
    memcpy(msg + k, "application/vnd.wfa.wsc", 23);
    k += 23;
    memcpy(msg + k, pl, sizeof(pl));
    k += sizeof(pl);
    nfc_ndef_rec_t r[1];
    CHECK_INT(parse(msg, k, r, 1), 1);
    CHECK_INT(r[0].kind, NFC_NDEF_WIFI);
    CHECK_STR(r[0].ssid, "Home");
    CHECK_STR(r[0].auth, "WPA2-PSK");
    CHECK_STR(r[0].net_key, "secret12");
}

static void test_two_and_long(void)
{
    static const uint8_t two[] = {
        0x91, 0x01, 0x04, 'T', 0x02, 'e', 'n', 'a',
        0x51, 0x01, 0x04, 'U', 0x01, 'a', '.', 'b',
    };
    nfc_ndef_rec_t r[4];
    CHECK_INT(parse(two, sizeof(two), r, 4), 2);
    CHECK_INT(r[0].kind, NFC_NDEF_TEXT);
    CHECK_INT(r[1].kind, NFC_NDEF_URI);
    CHECK_STR(r[1].text, "http://www.a.b");
    CHECK_INT(parse(two, sizeof(two), r, 1), 1);

    /* Non-short record: a 4-byte payload length. */
    static const uint8_t lr[] = {
        0xC1, 0x01, 0x00, 0x00, 0x00, 0x04, 'U', 0x05, '1', '2', '3',
    };
    CHECK_INT(parse(lr, sizeof(lr), r, 4), 1);
    CHECK_INT(r[0].kind, NFC_NDEF_URI);
    CHECK_STR(r[0].text, "tel:123");

    static const uint8_t other[] = { 0xD4, 0x04, 0x03, 'a', 'b', 'c', 'd', 1, 2, 3 };
    CHECK_INT(parse(other, sizeof(other), r, 4), 1);
    CHECK_INT(r[0].kind, NFC_NDEF_OTHER);
    CHECK_INT(r[0].payload_len, 3);
    CHECK_STR(r[0].type, "abcd");
}

static void test_defects(void)
{
    nfc_ndef_rec_t r[2];
    static const uint8_t chunked[] = { 0xB1, 0x01, 0x02, 'T', 0x00, 'x' };
    CHECK_INT(parse(chunked, sizeof(chunked), r, 2), -ENOTSUP);

    static const uint8_t over[] = { 0xD1, 0x01, 0x40, 'U', 0x04, 'e' };
    CHECK_INT(parse(over, sizeof(over), r, 2), -EBADMSG);

    for (size_t cut = 0; cut < 16; cut++) {
        static const uint8_t ok[] = { 0xD1, 0x01, 0x0C, 'U', 0x04, 'e', 'x', 'a', 'm', 'p', 'l', 'e',
                                      '.', 'c', 'o', 'm' };
        int rc = parse(ok, cut, r, 2);
        CHECK(rc == -EBADMSG || rc == 0);
    }

    static const uint8_t longhdr[] = { 0xC1, 0x01, 0x00, 0xFF, 0xFF, 0xFF, 'U' };
    CHECK_INT(parse(longhdr, sizeof(longhdr), r, 2), -EBADMSG);

    CHECK_INT(parse(NULL, 0, r, 2), 0);
}

static void test_tlv(void)
{
    size_t off = 99, len = 99;
    static const uint8_t good[] = { 0x00, 0x00, 0x03, 0x04, 0xD1, 0x01, 0x00, 'U', 0xFE };
    CHECK_INT(find(good, sizeof(good), &off, &len), 1);
    CHECK_INT(off, 4);
    CHECK_INT(len, 4);

    static const uint8_t lock_first[] = { 0x01, 0x03, 0xA0, 0x0C, 0x34, 0x03, 0x02, 0xAA, 0xBB, 0xFE };
    CHECK_INT(find(lock_first, sizeof(lock_first), &off, &len), 1);
    CHECK_INT(off, 7);

    static const uint8_t term[] = { 0xFE, 0x03, 0x02, 0xAA, 0xBB };
    CHECK_INT(find(term, sizeof(term), &off, &len), 0);
    static const uint8_t empty_area[] = { 0x00, 0x00, 0x00, 0x00 };
    CHECK_INT(find(empty_area, sizeof(empty_area), &off, &len), 0);

    static const uint8_t over[] = { 0x03, 0x20, 0xD1, 0x01 };
    CHECK_INT(find(over, sizeof(over), &off, &len), -EBADMSG);
    static const uint8_t cut_len[] = { 0x03 };
    CHECK_INT(find(cut_len, sizeof(cut_len), &off, &len), -EBADMSG);
    static const uint8_t long_form[] = { 0x03, 0xFF, 0x00 };
    CHECK_INT(find(long_form, sizeof(long_form), &off, &len), -EBADMSG);
    static const uint8_t long_ok[] = { 0x03, 0xFF, 0x00, 0x02, 0xAA, 0xBB };
    CHECK_INT(find(long_ok, sizeof(long_ok), &off, &len), 1);
    CHECK_INT(len, 2);
}

static void test_from_dev(void)
{
    static nfc_dev_t d;
    nfc_dev_init(&d, NFC_TYPE_NTAG215);
    static const uint8_t tlv[] = { 0x03, 0x10, 0xD1, 0x01, 0x0C, 'U', 0x04, 'e', 'x', 'a', 'm', 'p',
                                   'l', 'e', '.', 'c', 'o', 'm', 0xFE };
    memcpy(d.u.ul.data + 16, tlv, sizeof(tlv));
    d.u.ul.pages_read = 10;
    nfc_ndef_rec_t r[2];
    CHECK_INT(nfc_ndef_from_dev(&d, r, 2), 1);
    CHECK_STR(r[0].text, "https://example.com");
    d.u.ul.pages_read = 4;
    CHECK_INT(nfc_ndef_from_dev(&d, r, 2), 0);
    d.u.ul.pages_read = 6;
    CHECK_INT(nfc_ndef_from_dev(&d, r, 2), -EBADMSG);
    nfc_dev_init(&d, NFC_TYPE_CLASSIC_1K);
    CHECK_INT(nfc_ndef_from_dev(&d, r, 2), 0);
}

int main(void)
{
    test_uri();
    test_text();
    test_wifi();
    test_two_and_long();
    test_defects();
    test_tlv();
    test_from_dev();
    return t_report("test_nfc_ndef");
}
