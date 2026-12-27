/* Constant time: the secrets are marked uninitialised for clang's MemorySanitizer, which then stops at any branch and
 * any address that depends on them. */
#include <sanitizer/msan_interface.h>
#include <stdio.h>
#include <string.h>

#include "utils/includes.h"
#include "utils/common.h"
#include "common/defs.h"
#include "common/dragonfly.h"
#include "crypto/crypto.h"
#include "test_main.h"


const wifi_osi_funcs_t *wifi_funcs;
#define SECRET(p, n) __msan_allocated_memory(p, n)
#define PUBLIC(p, n) __msan_unpoison(p, n)

int os_get_random(unsigned char *buf, size_t len)
{
    static unsigned x = 0x2545f491;
    for (size_t i = 0; i < len; i++) x ^= x << 13, x ^= x >> 17, x ^= x << 5, buf[i] = (unsigned char)x;
    SECRET(buf, len);
    return 0;
}

static struct crypto_bignum *secret(size_t len)
{
    u8 b[48];
    os_get_random(b, len);
    return crypto_bignum_init_set(b, len);
}

int main(int argc, char **argv)
{
    (void)argv;
    struct crypto_ec *e = crypto_ec_init(19);
    const struct crypto_bignum *p = crypto_ec_get_prime(e), *n = crypto_ec_get_order(e);
    struct crypto_bignum *r = crypto_bignum_init(), *one = crypto_bignum_init_uint(1), *n1 = crypto_bignum_init();
    u8 bin[64], qr[32], qnr[32];
    int bad = 0, v;

    if (argc > 1) {  /* the detector works: a branch on a secret must stop the program */
        v = crypto_bignum_is_odd(secret(32));
        if (v) puts("odd");
        return 0;
    }
    crypto_bignum_sub(n, one, n1);
    for (int i = 0; i < 8; i++) {
        struct crypto_bignum *a = secret(32), *b = secret(32), *wide = secret(48);
        crypto_bignum_mod(wide, p, r);
        crypto_bignum_mod(a, n1, r);
        crypto_bignum_mulmod(a, b, p, r);
        crypto_bignum_mulmod(a, b, n, r);
        crypto_bignum_mulmod(wide, b, p, r);
        crypto_bignum_addmod(a, b, p, r);
        crypto_bignum_sqrmod(a, p, r);
        crypto_bignum_exptmod(a, n1, p, r);
        v = crypto_bignum_inverse(a, p, r);
        v = crypto_bignum_add(a, one, r);
        v = crypto_bignum_sub(a, b, r);
        v = crypto_bignum_cmp(a, b);
        v = crypto_bignum_is_zero(a) + crypto_bignum_is_one(a) + crypto_bignum_is_odd(a);
        v = crypto_bignum_legendre(a, p);
        v = crypto_bignum_to_bin(a, bin, sizeof(bin), 32);
        struct crypto_bignum *y2 = crypto_ec_point_compute_y_sqr(e, a);

        /* hostap's own blinded test of a residue, on this arithmetic; its result is what SAE branches on */
        struct crypto_bignum *q, *nq;
        for (int k = 0; k < 32; k++) qr[k] = 0, qnr[k] = 0;
        qr[31] = 4;    /* a square */
        qnr[31] = 3;   /* not one modulo p */
        q = crypto_bignum_init_set(qr, 32), nq = crypto_bignum_init_set(qnr, 32);
        if (crypto_bignum_legendre(q, p) != 1 || crypto_bignum_legendre(nq, p) != -1) bad++;

        struct crypto_ec_point *g = crypto_ec_point_from_bin(e, k_generator), *s = crypto_ec_point_init(e);
        if (crypto_bignum_rand(b, n)) bad++;                 /* in [0, n): a rejected draw is told */
        if (crypto_ec_point_mul(e, g, b, s)) bad++;          /* a secret scalar */
        if (crypto_ec_point_mul(e, s, b, s)) bad++;          /* a secret point too */
        crypto_ec_point_invert(e, s);
        if (crypto_ec_point_to_bin(e, s, bin, bin + 32)) bad++;
        PUBLIC(bin, 64);
        struct crypto_ec_point *back = crypto_ec_point_from_bin(e, bin);
        if (!back) bad++;                                    /* the result is right, not only quiet */
        crypto_bignum_deinit(a, 1), crypto_bignum_deinit(b, 1), crypto_bignum_deinit(wide, 1), crypto_bignum_deinit(y2, 1);
        crypto_bignum_deinit(q, 1), crypto_bignum_deinit(nq, 1);
        crypto_ec_point_deinit(g, 1), crypto_ec_point_deinit(s, 1), crypto_ec_point_deinit(back, 1);
    }
    (void)v;
    printf("constant time %s\n", bad ? "FAILED" : "PASSED");
    return bad;
}
