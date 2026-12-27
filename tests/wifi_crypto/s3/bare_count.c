/* The instructions the compiler's own output executes, for one secret and another: the emulator counts them, and the
 * numbers must be the same. */
#include "utils/includes.h"
#include "utils/common.h"
#include "common/defs.h"
#include "crypto/crypto.h"
#include "test_main.h"

#define SYS_WRITE 4
#define STDOUT    1
#define JUMP      500000u  /* ticks the emulator's clock also skips, now and then, when it lets its idle second core run */

const wifi_osi_funcs_t *wifi_funcs;
static uint8_t s_heap[32768] __attribute__((aligned(16)));
static size_t s_used;
static int s_failed;

void *malloc(size_t n) { void *p = s_heap + s_used; s_used += (n + 15) & ~(size_t)15; return p; }
void *calloc(size_t n, size_t s) { return malloc(n * s); }  /* never reused: still zero */
void free(void *p) { (void)p; }
int os_get_random(unsigned char *b, size_t n) { while (n--) *b++ = 0x5a; return 0; }

static void put(const char *text)
{
    register int a2 __asm__("a2") = SYS_WRITE;
    register int a3 __asm__("a3") = STDOUT;
    register const char *a4 __asm__("a4") = text;
    register size_t a5 __asm__("a5") = strlen(text);
    __asm__ volatile("simcall" : "+r"(a2), "+r"(a3) : "r"(a4), "r"(a5) : "memory");
}

static void put_number(uint32_t v)
{
    char b[12];
    int i = sizeof(b) - 1;
    b[i] = 0;
    do b[--i] = (char)('0' + v % 10); while (v /= 10);
    put(b + i);
}

static uint32_t ticks(void)
{
    uint32_t c;
    __asm__ volatile("rsr.ccount %0" : "=a"(c));
    return c;
}

static const char *const k_secrets[] = {
    "0000000000000000000000000000000000000000000000000000000000000002",
    "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc63254f",  /* n - 2 */
    "8000000000000000000000000000000000000000000000000000000000000000",
    "7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff",
    "00000000ffffffff00000000ffffffff00000000ffffffff00000000ffffffff",
    "c51e4753afdec1e6b6c6a5b992f43f8dd0c7a8933072708b6522468b2ffb06fd",
};
#define SECRETS ARRAY_SIZE(k_secrets)

static struct crypto_bignum *secret(const char *hex)
{
    uint8_t b[32];
    for (int i = 0; i < 32; i++) {
        int hi = hex[2 * i], lo = hex[2 * i + 1];
        b[i] = (uint8_t)((hi <= '9' ? hi - '0' : hi - 'a' + 10) << 4 | (lo <= '9' ? lo - '0' : lo - 'a' + 10));
    }
    return crypto_bignum_init_set(b, 32);
}

static void verdict(const char *name, const uint32_t *t)
{
    int same = 1;
    uint32_t least = t[0];
    for (size_t i = 1; i < SECRETS; i++) {
        uint32_t apart = (t[i] + JUMP - t[0] % JUMP) % JUMP;
        if (apart > 1 && apart < JUMP - 1) same = 0;  /* one is the clock's rounding */
        if (t[i] < least) least = t[i];
    }
    put(name);
    put(": ");
    put_number(least);
    put(same ? " ticks for every secret\n" : " ticks for one, FAILED:");
    for (size_t i = 0; !same && i < SECRETS; i++) put(" "), put_number(t[i]);
    if (!same) put("\n"), s_failed = 1;
}

#define SAME(name, call) do { \
    uint32_t t[SECRETS]; \
    for (size_t i = 0; i < SECRETS; i++) { \
        const struct crypto_bignum *k = secret(k_secrets[i]); \
        const struct crypto_ec_point *q = points[i]; \
        (void)k; (void)q; \
        uint32_t from = ticks(); \
        call; \
        t[i] = ticks() - from; \
    } \
    verdict(name, t); \
} while (0)

int main(void)
{
    struct crypto_ec *e = crypto_ec_init(19);
    const struct crypto_bignum *p = crypto_ec_get_prime(e), *n = crypto_ec_get_order(e);
    struct crypto_ec_point *g = crypto_ec_point_from_bin(e, k_generator), *r = crypto_ec_point_init(e), *points[SECRETS];
    struct crypto_bignum *z = crypto_bignum_init();
    uint8_t out[48];

    uint32_t from = ticks();
    __asm__ volatile(".rept 1000\n nop.n\n .endr");
    put("a thousand instructions: ");
    put_number(ticks() - from);
    put(" ticks\n");
    for (size_t i = 0; i < SECRETS; i++) {
        points[i] = crypto_ec_point_init(e);
        if (crypto_ec_point_mul(e, g, secret(k_secrets[i]), points[i])) s_failed = 1;
    }
    crypto_ec_point_mul(e, g, secret(k_secrets[0]), r);  /* the caches of the emulator are warm */
    SAME("a secret scalar", crypto_ec_point_mul(e, g, k, r));
    SAME("a secret point", crypto_ec_point_mul(e, q, secret(k_secrets[5]), r));
    SAME("a sum of points", crypto_ec_point_add(e, q, g, r));
    SAME("product modulo p", crypto_bignum_mulmod(k, k, p, z));
    SAME("product modulo n", crypto_bignum_mulmod(k, k, n, z));
    SAME("sum modulo n", crypto_bignum_addmod(k, k, n, z));
    SAME("remainder", crypto_bignum_mod(k, n, z));
    SAME("inverse", crypto_bignum_inverse(k, p, z));
    SAME("quadratic residue", crypto_bignum_legendre(k, p));
    SAME("curve equation", crypto_ec_point_compute_y_sqr(e, k));
    SAME("bytes", crypto_bignum_to_bin(k, out, 32, 32));
    SAME("comparison", crypto_bignum_cmp(k, n));
    put(s_failed ? "instruction count FAILED\n" : "instruction count PASSED\n");
    return s_failed;
}
