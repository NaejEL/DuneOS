/*
 * test_nfc_dict — the Classic key dictionary parser (sdk/nfc/nfc_dict.c)
 * against fixtures/nfc/mf_classic_dict_user.nfc.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/nfc_dict.h"
#include "tassert.h"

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

static void test_fixture(void)
{
    size_t n;
    char *text = slurp("fixtures/nfc/mf_classic_dict_user.nfc", &n);
    uint8_t keys[16][NFC_KEY_LEN];
    unsigned rejected = 99;

    int count = nfc_dict_parse(text, n, keys, 16, &rejected);
    CHECK_INT(count, 4);
    CHECK_INT(rejected, 3);
    static const uint8_t want[4][6] = {
        { 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5 },
        { 0xD3, 0xF7, 0xD3, 0xF7, 0xD3, 0xF7 },
        { 0x11, 0x22, 0x33, 0x44, 0x55, 0x66 },
        { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF },
    };
    for (int i = 0; i < 4; i++) CHECK(memcmp(keys[i], want[i], 6) == 0);

    CHECK_INT(nfc_dict_parse(text, n, keys, 2, &rejected), 2);
    CHECK_INT(nfc_dict_parse(text, n, keys, 16, NULL), 4);
    free(text);
}

static void test_lines(void)
{
    uint8_t k[NFC_KEY_LEN];
    CHECK_INT(nfc_dict_line("FFFFFFFFFFFF", 12, k), 1);
    CHECK_INT(nfc_dict_line("ffffffffffff\r", 13, k), 1);
    CHECK_INT(nfc_dict_line("  a0a1a2a3a4a5  ", 16, k), 1);
    CHECK_INT(k[0], 0xA0);
    CHECK_INT(nfc_dict_line("", 0, k), 0);
    CHECK_INT(nfc_dict_line("# note", 6, k), 0);
    CHECK_INT(nfc_dict_line("\r", 1, k), 0);
    CHECK_INT(nfc_dict_line("FFFFFFFFFFF", 11, k), -EINVAL);
    CHECK_INT(nfc_dict_line("FFFFFFFFFFFFF", 13, k), -EINVAL);
    CHECK_INT(nfc_dict_line("FFFFFFFFFFFZ", 12, k), -EINVAL);
}

static void test_defaults(void)
{
    static const uint8_t must[4][6] = {
        { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF },
        { 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5 },
        { 0xD3, 0xF7, 0xD3, 0xF7, 0xD3, 0xF7 },
        { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
    };
    for (int m = 0; m < 4; m++) {
        int found = 0;
        for (int i = 0; i < NFC_DICT_DEFAULT_COUNT; i++)
            if (memcmp(nfc_dict_defaults[i], must[m], 6) == 0) found = 1;
        CHECK(found);
    }
    for (int i = 0; i < NFC_DICT_DEFAULT_COUNT; i++)
        for (int j = i + 1; j < NFC_DICT_DEFAULT_COUNT; j++)
            CHECK(memcmp(nfc_dict_defaults[i], nfc_dict_defaults[j], 6) != 0);
}

int main(void)
{
    test_fixture();
    test_lines();
    test_defaults();
    return t_report("test_nfc_dict");
}
