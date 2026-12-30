/* The PC's side of test_main.c: two "cores" (threads) on one engine model, and what stays in memory afterwards. */
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "utils/includes.h"
#include "utils/common.h"
#include "common/defs.h"
#include "crypto/aes.h"
#include "crypto/crypto.h"

#include "duneos/hal_crypto.h"
#include "engine_model.h"
#include "ref.h"
#include "test_main.h"
#include "cases.h"

const wifi_osi_funcs_t *wifi_funcs;

int test_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vprintf(fmt, ap);
    va_end(ap);
    return n;
}

int os_get_random(unsigned char *buf, size_t len)
{
    static FILE *f;
    if (!f) f = fopen("/dev/urandom", "rb");
    return fread(buf, 1, len, f) == len ? 0 : -1;
}

/* --- What free() receives --- */

#define KEPT 128
static unsigned char s_freed[KEPT];
void __real_free(void *p);
void __wrap_free(void *p);
void __wrap_free(void *p)
{
    if (p) {
        size_t n = malloc_usable_size(p);
        memset(s_freed, 0, KEPT);
        memcpy(s_freed, p, n < KEPT ? n : KEPT);
    }
    __real_free(p);
}

static int freed_holds(const void *secret, size_t len)
{
    for (size_t at = 0; at + len <= KEPT; at++)
        if (!memcmp(s_freed + at, secret, len)) return 1;
    return 0;
}

static int expect(int ok, const char *what)
{
    t_checks++;
    if (!ok) t_failed++, printf("FAILED %s\n", what);
    return ok;
}

static void test_wipes(void)
{
    static const u8 secret[33] = "the secret of this test 01234567";
    struct crypto_bignum *n = crypto_bignum_init_set(secret, 32);
    crypto_bignum_deinit(n, 0);
    expect(!freed_holds(secret, 4) && !freed_holds("4567", 4) && !freed_holds("7654", 4), "a big number is erased");
    void *c = aes_encrypt_init(secret, 32);
    u8 block[16];
    aes_encrypt(c, secret, block);
    aes_encrypt_deinit(c);
    expect(!freed_holds(secret, 4) && !freed_holds(secret + 28, 4), "an AES key is erased");
    expect(!model_holds(secret, 4) && !model_holds(secret + 28, 4) && !model_holds(block, 4), "the AES engine is erased");
    struct crypto_ecdh *k = crypto_ecdh_init(19);
    u8 priv[32];
    memcpy(priv, k, 32);
    crypto_ecdh_deinit(k);
    expect(!freed_holds(priv, 4), "an ECDH key is erased");
    struct crypto_ec *e = crypto_ec_init(19);
    struct crypto_ec_point *p = crypto_ec_point_from_bin(e, k_generator);
    memcpy(priv, p, 32);
    crypto_ec_point_deinit(p, 0);
    expect(!freed_holds(priv, 4), "a point is erased");
    crypto_ec_deinit(e);
    u8 mac[32];
    const u8 *addr[] = { secret };
    const size_t len[] = { 32 };
    sha256_vector(1, addr, len, mac);
    expect(!model_holds(secret, 4) && !model_holds(mac, 4), "the SHA engine is erased");
    expect(model_clocks_off(), "the engines' clocks are off");
}

static void *core(void *arg)
{
    unsigned seed = (unsigned)(size_t)arg;
    long wrong = 0;
    for (int i = 0; i < 4000; i++) {
        u8 key[32], in[16], out[16], want[16], data[130], got[32];
        for (size_t k = 0; k < sizeof(data); k++) data[k] = (u8)rand_r(&seed);
        memcpy(key, data, 32), memcpy(in, data + 32, 16);
        size_t key_len = i & 1 ? 16 : 32;
        void *c = i & 2 ? aes_encrypt_init(key, key_len) : aes_decrypt_init(key, key_len);
        (i & 2 ? aes_encrypt : aes_decrypt)(c, in, out);
        ref_aes_block(key, key_len, !(i & 2), in, want);
        wrong += memcmp(out, want, 16) != 0;
        aes_encrypt_deinit(c);
        const u8 *addr[] = { data };
        const size_t len[] = { 55 };  /* the longest message of one block */
        uint32_t h[8], block[16] = { 0 };
        memcpy(block, data, 55);
        ((u8 *)block)[55] = 0x80;
        WPA_PUT_BE32((u8 *)block + 60, 55 * 8);
        static const u8 iv1[20] = { 0x67, 0x45, 0x23, 0x01, 0xef, 0xcd, 0xab, 0x89, 0x98, 0xba, 0xdc, 0xfe, 0x10, 0x32, 0x54, 0x76, 0xc3, 0xd2, 0xe1, 0xf0 };
        memcpy(h, iv1, 20);
        ref_sha1_block(h, (u8 *)block);
        sha1_vector(1, addr, len, got);
        wrong += memcmp(got, h, 20) != 0;
    }
    return (void *)wrong;
}

int main(void)
{
    test_all(k_cases, ARRAY_SIZE(k_cases), 600);
    test_wipes();
    pthread_t t[2];
    void *wrong[2];
    for (size_t i = 0; i < 2; i++) pthread_create(&t[i], NULL, core, (void *)(i + 1));
    for (int i = 0; i < 2; i++) pthread_join(t[i], &wrong[i]);
    expect(!wrong[0] && !wrong[1], "two cores at once");
    expect(model_clocks_off(), "the engines' clocks are off after two cores");
    expect(!model_faults, "the engines were used as the chip allows");
    printf("wifi_crypto %s: %d checks, %d failed\n", t_failed ? "FAILED" : "PASSED", t_checks, t_failed);
    return t_failed != 0;
}
