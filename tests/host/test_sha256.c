/*
 * SERIAL-RX-01: the shipped SHA-256 (lib/sha256) against the FIPS 180-4 vectors, and chunking
 * across every block boundary.
 */
#include <stdlib.h>

#include "duneos/sha256.h"
#include "tassert.h"

static void digest_hex(const void *data, size_t len, size_t step, char *hex)
{
    sha256_ctx_t c;
    uint8_t d[SHA256_DIGEST_LEN];
    sha256_init(&c);
    for (size_t off = 0; off < len; off += step) {
        size_t n = len - off < step ? len - off : step;
        sha256_update(&c, (const uint8_t *)data + off, n);
    }
    sha256_final(&c, d);
    sha256_hex(d, hex);
}

int main(void)
{
    char hex[SHA256_HEX_LEN];

    digest_hex("", 0, 1, hex);
    CHECK_STR(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    digest_hex("abc", 3, 3, hex);
    CHECK_STR(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const char *two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    digest_hex(two, strlen(two), 64, hex);
    CHECK_STR(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    uint8_t *million = malloc(1000000);
    memset(million, 'a', 1000000);
    digest_hex(million, 1000000, 1000000, hex);
    CHECK_STR(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    digest_hex(million, 1000000, 977, hex);
    CHECK_STR(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    for (size_t len = 50; len <= 130; len++) {
        char whole[SHA256_HEX_LEN];
        digest_hex(million, len, len, whole);
        for (size_t step = 1; step <= 70; step += 13) {
            digest_hex(million, len, step, hex);
            CHECK_STR(hex, whole);
        }
    }
    free(million);
    return t_report("test_sha256");
}
