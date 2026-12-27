/*
 * hostap's big number, elliptic curve, ECDH and ECDSA functions (crypto.h) on p256-m, for the one group the
 * supplicant enables: IANA group 19, NIST P-256 (g_allowed_groups in esp_wpa3.c).
 *
 * The curve and field arithmetic is p256-m's, included unmodified to reach the functions its header keeps to itself.
 * What hostap asks beyond it is here: values up to 384 bits (the hash to element of SAE H2E), powers with a public
 * exponent, and the checks. A secret decides no branch and no address, but for the answers told(): whether a value is
 * in range or a point is at infinity. tests/wifi_crypto runs the file with the secrets marked, to prove it.
 */
#include "p256-m.c"

#include "utils/includes.h"
#include "utils/common.h"
#include "utils/wpabuf.h"
#include "crypto/crypto.h"

#define GROUP_P256   19   /* IANA "Group Description" of RFC 2409 */
#define P256_LEN     32   /* bytes of a coordinate and of a scalar */
#define P256_WORDS   8
#define BN_WORDS     12   /* 384 bits: hash_to_field's ceil((256 + 128) / 8) = 48 bytes, the largest value of group 19 */
#define BN_LEN       (BN_WORDS * sizeof(uint32_t))
#define LADDER_STACK 640  /* bytes of stack p256-m's scalar_mult() and what it calls take on the Xtensa, rounded up */
#define RAND_TRIES   100  /* a draw below a modulus just under 2^256 fails once in 2^32 */

struct crypto_bignum {
    uint32_t w[BN_WORDS];  /* little-endian words */
};

/* Montgomery form, affine; (0, 0) is the point at infinity, as in p256-m. */
struct crypto_ec_point {
    uint32_t x[P256_WORDS], y[P256_WORDS];
};

struct crypto_ec {
    struct crypto_bignum p, n, b;
};

struct crypto_ecdh {
    uint8_t priv[P256_LEN], pub[2 * P256_LEN];
};

struct crypto_ec_key {
    uint8_t pub[2 * P256_LEN];
};

int p256_generate_random(uint8_t *output, unsigned output_size)
{
    return os_get_random(output, output_size);
}

/* --- Words ------------------------------------------------------------------ */

/* A yes or no about a secret that hostap branches on as well: p256-m's marker, nothing outside that proof. */
static uint32_t told(uint32_t answer)
{
    CT_UNPOISON(&answer, sizeof(answer));
    return answer;
}

/* 1 when x is 0, else 0, without a branch. */
static uint32_t is_zero_word(uint32_t x)
{
    return 1u ^ ((x | (0u - x)) >> 31);
}

static uint32_t or_words(const uint32_t *w, size_t count)
{
    uint32_t any = 0;
    for (size_t i = 0; i < count; i++) any |= w[i];
    return any;
}

static uint32_t bn_sub_words(uint32_t *z, const uint32_t *x, const uint32_t *y)
{
    uint32_t borrow = 0;
    for (size_t i = 0; i < BN_WORDS; i++) borrow = u32_subc(x[i], y[i], &z[i], borrow);
    return borrow;
}

static void bn_wipe(void *p, size_t len)
{
    forced_memzero(p, len);
}

/* p256-m erases its callers' copies of a scalar, not the one scalar_mult() worked on: called right after it, this takes
 * the same place on the stack. */
static __attribute__((noinline)) void wipe_ladder(void)
{
    uint8_t below[LADDER_STACK];
    bn_wipe(below, sizeof(below));
}

/* The field or the scalar ring a public modulus names; NULL for any other. */
static const m256_mod *mod_of(const struct crypto_bignum *m)
{
    if (or_words(m->w + P256_WORDS, BN_WORDS - P256_WORDS)) return NULL;
    if (u256_diff(m->w, p256_p.m) == 0) return &p256_p;
    if (u256_diff(m->w, p256_n.m) == 0) return &p256_n;
    return NULL;
}

/* z = a mod m, bit by bit: the time depends on nothing but BN_WORDS. m in [1, 2^256). */
static void reduce(uint32_t z[P256_WORDS], const struct crypto_bignum *a, const uint32_t m[P256_WORDS])
{
    uint32_t r[P256_WORDS] = { 0 }, less[P256_WORDS];
    for (size_t i = BN_WORDS * 32; i-- > 0;) {
        uint32_t carry = (a->w[i / 32] >> (i % 32)) & 1;
        for (size_t k = 0; k < P256_WORDS; k++) {
            uint32_t top = r[k] >> 31;
            r[k] = r[k] << 1 | carry;
            carry = top;
        }
        uint32_t borrow = u256_sub(less, r, m);
        u256_cmov(r, less, carry | (1 - borrow));
    }
    os_memcpy(z, r, sizeof(r));
    bn_wipe(r, sizeof(r));
    bn_wipe(less, sizeof(less));
}

/* a mod m in Montgomery form. p and n are above 2^255, so one subtraction reduces any 256-bit value. */
static void load(uint32_t z[P256_WORDS], const struct crypto_bignum *a, const m256_mod *mod)
{
    if (told(or_words(a->w + P256_WORDS, BN_WORDS - P256_WORDS) != 0)) {
        reduce(z, a, mod->m);
    } else {
        uint32_t less[P256_WORDS];
        uint32_t borrow = u256_sub(less, a->w, mod->m);
        os_memcpy(z, a->w, sizeof(less));
        u256_cmov(z, less, 1 - borrow);
        bn_wipe(less, sizeof(less));
    }
    m256_prep(z, mod);
}

static void set_words(struct crypto_bignum *r, const uint32_t w[P256_WORDS])
{
    os_memcpy(r->w, w, P256_LEN);
    os_memset(r->w + P256_WORDS, 0, BN_LEN - P256_LEN);
}

/* r = z out of Montgomery form; z is erased. */
static void store(struct crypto_bignum *r, uint32_t z[P256_WORDS], const m256_mod *mod)
{
    m256_done(z, mod);
    set_words(r, z);
    bn_wipe(z, P256_LEN);
}

/* z = a^e. The exponent is public (p - 2, (p - 1) / 2, (p + 1) / 4, 3), as in p256-m's m256_inv. */
static void power(uint32_t z[P256_WORDS], const uint32_t a[P256_WORDS], const struct crypto_bignum *e, const m256_mod *mod)
{
    uint32_t base[P256_WORDS];
    os_memcpy(base, a, sizeof(base));
    m256_set32(z, 1, mod);
    size_t bits = BN_WORDS * 32;
    while (bits > 0 && ((e->w[(bits - 1) / 32] >> ((bits - 1) % 32)) & 1) == 0) bits--;
    while (bits-- > 0) {
        m256_mul(z, z, z, mod);
        if ((e->w[bits / 32] >> (bits % 32)) & 1) m256_mul(z, z, base, mod);
    }
    bn_wipe(base, sizeof(base));
}

/* --- crypto_bignum ----------------------------------------------------------- */

struct crypto_bignum *crypto_bignum_init(void)
{
    return os_zalloc(sizeof(struct crypto_bignum));
}

struct crypto_bignum *crypto_bignum_init_set(const u8 *buf, size_t len)
{
    for (; len > BN_LEN; buf++, len--)
        if (*buf) return NULL;
    struct crypto_bignum *n = crypto_bignum_init();
    if (!n) return NULL;
    for (size_t i = 0; i < len; i++) n->w[i / 4] |= (uint32_t)buf[len - 1 - i] << (i % 4 * 8);
    return n;
}

struct crypto_bignum *crypto_bignum_init_uint(unsigned int val)
{
    struct crypto_bignum *n = crypto_bignum_init();
    if (n) n->w[0] = val;
    return n;
}

void crypto_bignum_deinit(struct crypto_bignum *n, int clear)
{
    (void)clear;  /* always: 48 bytes cost nothing */
    if (n) bn_wipe(n, sizeof(*n));
    os_free(n);
}

int crypto_bignum_to_bin(const struct crypto_bignum *a, u8 *buf, size_t buflen, size_t padlen)
{
    size_t len = padlen;
    if (len == 0) {  /* no caller of the supplicant writes a secret without padding */
        len = BN_LEN;
        while (len > 0 && (uint8_t)(a->w[(len - 1) / 4] >> ((len - 1) % 4 * 8)) == 0) len--;
    }
    if (len > buflen) return -1;
    uint32_t lost = 0;
    for (size_t i = 0; i < BN_LEN || i < len; i++) {
        uint8_t byte = i < BN_LEN ? (uint8_t)(a->w[i / 4] >> (i % 4 * 8)) : 0;
        if (i < len) buf[len - 1 - i] = byte;
        else lost |= byte;
    }
    return told(lost != 0) ? -1 : (int)len;
}

int crypto_bignum_rand(struct crypto_bignum *r, const struct crypto_bignum *m)
{
    if (or_words(m->w + P256_WORDS, BN_WORDS - P256_WORDS) || !or_words(m->w, P256_WORDS)) return -1;
    size_t bits = P256_WORDS * 32;  /* of the modulus, public */
    while (((m->w[(bits - 1) / 32] >> ((bits - 1) % 32)) & 1) == 0) bits--;
    uint32_t w[P256_WORDS], less[P256_WORDS];
    int ret = -1;
    for (int i = 0; i < RAND_TRIES && ret; i++) {
        if (os_get_random((u8 *)w, sizeof(w))) break;
        for (size_t k = bits; k < P256_WORDS * 32; k++) w[k / 32] &= ~(1u << (k % 32));
        if (told(u256_sub(less, w, m->w))) {
            set_words(r, w);
            ret = 0;
        }
    }
    bn_wipe(w, sizeof(w));
    bn_wipe(less, sizeof(less));
    return ret;
}

int crypto_bignum_add(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    uint32_t carry = 0;
    for (size_t i = 0; i < BN_WORDS; i++) carry = u32_addc(a->w[i], b->w[i], &c->w[i], carry);
    return -(int)carry;
}

int crypto_bignum_sub(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    return -(int)bn_sub_words(c->w, a->w, b->w);  /* there are no negative numbers here */
}

int crypto_bignum_mod(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    uint32_t r[P256_WORDS];
    if (or_words(b->w + P256_WORDS, BN_WORDS - P256_WORDS) || !or_words(b->w, P256_WORDS)) return -1;
    reduce(r, a, b->w);
    set_words(c, r);
    bn_wipe(r, sizeof(r));
    return 0;
}

int crypto_bignum_exptmod(const struct crypto_bignum *a, const struct crypto_bignum *b, const struct crypto_bignum *c,
                          struct crypto_bignum *d)
{
    const m256_mod *mod = mod_of(c);
    uint32_t base[P256_WORDS], z[P256_WORDS];
    if (!mod) return -1;
    load(base, a, mod);
    power(z, base, b, mod);
    store(d, z, mod);
    bn_wipe(base, sizeof(base));
    return 0;
}

int crypto_bignum_inverse(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    const m256_mod *mod = mod_of(b);
    uint32_t z[P256_WORDS];
    if (!mod) return -1;
    load(z, a, mod);
    m256_inv(z, z, mod);
    store(c, z, mod);
    return -crypto_bignum_is_zero(c);  /* only 0 has none */
}

int crypto_bignum_div(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    (void)a; (void)b; (void)c;
    return -1;  /* finite field groups only, and none is enabled */
}

int crypto_bignum_addmod(const struct crypto_bignum *a, const struct crypto_bignum *b, const struct crypto_bignum *c,
                         struct crypto_bignum *d)
{
    const m256_mod *mod = mod_of(c);
    uint32_t x[P256_WORDS], y[P256_WORDS];
    if (!mod) return -1;
    load(x, a, mod);
    load(y, b, mod);
    m256_add(x, x, y, mod);
    store(d, x, mod);
    bn_wipe(y, sizeof(y));
    return 0;
}

int crypto_bignum_mulmod(const struct crypto_bignum *a, const struct crypto_bignum *b, const struct crypto_bignum *c,
                         struct crypto_bignum *d)
{
    const m256_mod *mod = mod_of(c);
    uint32_t x[P256_WORDS], y[P256_WORDS];
    if (!mod) return -1;
    load(x, a, mod);
    load(y, b, mod);
    m256_mul(x, x, y, mod);
    store(d, x, mod);
    bn_wipe(y, sizeof(y));
    return 0;
}

int crypto_bignum_sqrmod(const struct crypto_bignum *a, const struct crypto_bignum *b, struct crypto_bignum *c)
{
    return crypto_bignum_mulmod(a, a, b, c);
}

int crypto_bignum_rshift(const struct crypto_bignum *a, int n, struct crypto_bignum *r)
{
    if (n < 0) return -1;
    size_t words = (size_t)n / 32, bits = (size_t)n % 32;
    for (size_t i = 0; i < BN_WORDS; i++) {
        uint32_t lo = i + words < BN_WORDS ? a->w[i + words] : 0;
        uint32_t hi = i + words + 1 < BN_WORDS ? a->w[i + words + 1] : 0;
        r->w[i] = bits ? lo >> bits | hi << (32 - bits) : lo;
    }
    return 0;
}

int crypto_bignum_cmp(const struct crypto_bignum *a, const struct crypto_bignum *b)
{
    uint32_t t[BN_WORDS];
    uint32_t below = bn_sub_words(t, a->w, b->w), above = bn_sub_words(t, b->w, a->w);
    bn_wipe(t, sizeof(t));
    return (int)above - (int)below;
}

int crypto_bignum_is_zero(const struct crypto_bignum *a)
{
    return (int)is_zero_word(or_words(a->w, BN_WORDS));
}

int crypto_bignum_is_one(const struct crypto_bignum *a)
{
    return (int)is_zero_word((a->w[0] ^ 1u) | or_words(a->w + 1, BN_WORDS - 1));
}

int crypto_bignum_is_odd(const struct crypto_bignum *a)
{
    return (int)(a->w[0] & 1);
}

/* Euler's criterion, as hostap does it with the libraries that have no constant-time Jacobi symbol. */
int crypto_bignum_legendre(const struct crypto_bignum *a, const struct crypto_bignum *p)
{
    struct crypto_bignum e;
    if (mod_of(p) != &p256_p) return -2;
    (void)crypto_bignum_rshift(p, 1, &e);  /* p is odd: (p - 1) / 2 */
    if (crypto_bignum_exptmod(a, &e, p, &e)) return -2;
    int zero = crypto_bignum_is_zero(&e), one = crypto_bignum_is_one(&e);
    bn_wipe(&e, sizeof(e));
    return 2 * one + zero - 1;
}

/* --- crypto_ec ----------------------------------------------------------------- */

struct crypto_ec *crypto_ec_init(int group)
{
    if (group != GROUP_P256) return NULL;
    struct crypto_ec *e = os_zalloc(sizeof(*e));
    if (!e) return NULL;
    uint32_t b[P256_WORDS];
    set_words(&e->p, p256_p.m);
    set_words(&e->n, p256_n.m);
    os_memcpy(b, p256_b, sizeof(b));
    store(&e->b, b, &p256_p);
    return e;
}

void crypto_ec_deinit(struct crypto_ec *e)
{
    os_free(e);
}

size_t crypto_ec_prime_len(struct crypto_ec *e)      { (void)e; return P256_LEN; }
size_t crypto_ec_prime_len_bits(struct crypto_ec *e) { (void)e; return P256_LEN * 8; }
size_t crypto_ec_order_len(struct crypto_ec *e)      { (void)e; return P256_LEN; }

const struct crypto_bignum *crypto_ec_get_prime(struct crypto_ec *e) { return &e->p; }
const struct crypto_bignum *crypto_ec_get_order(struct crypto_ec *e) { return &e->n; }
const struct crypto_bignum *crypto_ec_get_b(struct crypto_ec *e)     { return &e->b; }

/* The caller frees it. */
struct crypto_bignum *crypto_ec_get_a(struct crypto_ec *e)
{
    struct crypto_bignum *a = crypto_bignum_init_uint(3);
    if (a) (void)crypto_bignum_sub(&e->p, a, a);
    return a;
}

struct crypto_ec_point *crypto_ec_point_init(struct crypto_ec *e)
{
    (void)e;
    return os_zalloc(sizeof(struct crypto_ec_point));
}

void crypto_ec_point_deinit(struct crypto_ec_point *p, int clear)
{
    (void)clear;
    if (p) bn_wipe(p, sizeof(*p));
    os_free(p);
}

static uint32_t at_infinity(const struct crypto_ec_point *p)
{
    return told(is_zero_word(u256_diff0(p->x) | u256_diff0(p->y)));
}

int crypto_ec_point_to_bin(struct crypto_ec *e, const struct crypto_ec_point *point, u8 *x, u8 *y)
{
    (void)e;
    if (at_infinity(point)) return -1;
    if (x) m256_to_bytes(x, point->x, &p256_p);
    if (y) m256_to_bytes(y, point->y, &p256_p);
    return 0;
}

/* NULL for a coordinate that is not below p and for a point off the curve. P-256 has a cofactor of 1: a point on the
 * curve is in the group. */
struct crypto_ec_point *crypto_ec_point_from_bin(struct crypto_ec *e, const u8 *val)
{
    struct crypto_ec_point *p = crypto_ec_point_init(e);
    if (p && point_from_bytes(p->x, p->y, val)) {
        crypto_ec_point_deinit(p, 1);
        return NULL;
    }
    return p;
}

/* Takes another path when a = b or a = -b. SAE adds a point the peer cannot choose equal to the other: it would have to
 * know the password element. */
int crypto_ec_point_add(struct crypto_ec *e, const struct crypto_ec_point *a, const struct crypto_ec_point *b,
                        struct crypto_ec_point *c)
{
    struct crypto_ec_point r;
    (void)e;
    if (at_infinity(a)) r = *b;
    else if (at_infinity(b)) r = *a;
    else point_add_or_double_leaky(r.x, r.y, a->x, a->y, b->x, b->y);
    *c = r;
    bn_wipe(&r, sizeof(r));
    return 0;
}

/* p256-m's signed ladder: 255 times one doubling and one addition, whatever the scalar. The scalar is in [1, n - 1]
 * and the point is not at infinity, or the call fails. */
int crypto_ec_point_mul(struct crypto_ec *e, const struct crypto_ec_point *p, const struct crypto_bignum *b,
                        struct crypto_ec_point *res)
{
    struct crypto_bignum t;
    struct crypto_ec_point r;
    uint32_t in_range = bn_sub_words(t.w, b->w, e->n.w) & (1u ^ (uint32_t)crypto_bignum_is_zero(b));
    bn_wipe(&t, sizeof(t));
    if (!told(in_range) || at_infinity(p)) return -1;
    scalar_mult(r.x, r.y, p->x, p->y, b->w);
    wipe_ladder();
    *res = r;
    bn_wipe(&r, sizeof(r));
    return 0;
}

int crypto_ec_point_invert(struct crypto_ec *e, struct crypto_ec_point *p)
{
    const uint32_t zero[P256_WORDS] = { 0 };
    uint32_t y[P256_WORDS];
    (void)e;
    m256_sub_p(y, zero, p->y);
    os_memcpy(p->y, y, sizeof(y));
    bn_wipe(y, sizeof(y));
    return 0;
}

/* z = x^3 - 3x + b, Montgomery form */
static void curve_rhs(uint32_t z[P256_WORDS], const uint32_t x[P256_WORDS])
{
    m256_mul_p(z, x, x);
    m256_mul_p(z, z, x);
    for (int i = 0; i < 3; i++) m256_sub_p(z, z, x);
    m256_add_p(z, z, p256_b);
}

struct crypto_bignum *crypto_ec_point_compute_y_sqr(struct crypto_ec *e, const struct crypto_bignum *x)
{
    uint32_t xm[P256_WORDS], z[P256_WORDS];
    (void)e;
    struct crypto_bignum *r = crypto_bignum_init();
    if (!r) return NULL;
    load(xm, x, &p256_p);
    curve_rhs(z, xm);
    store(r, z, &p256_p);
    bn_wipe(xm, sizeof(xm));
    return r;
}

int crypto_ec_point_is_at_infinity(struct crypto_ec *e, const struct crypto_ec_point *p)
{
    (void)e;
    return (int)at_infinity(p);
}

int crypto_ec_point_is_on_curve(struct crypto_ec *e, const struct crypto_ec_point *p)
{
    (void)e;
    return point_check(p->x, p->y) == 0;
}

int crypto_ec_point_cmp(const struct crypto_ec *e, const struct crypto_ec_point *a, const struct crypto_ec_point *b)
{
    (void)e;
    return (u256_diff(a->x, b->x) | u256_diff(a->y, b->y)) != 0;
}

/* The point of a public x coordinate whose y has the given parity. 0, or -1 when x is on no point. */
static int decompress(uint8_t pub[2 * P256_LEN], const uint8_t x[P256_LEN], uint32_t y_odd)
{
    static const struct crypto_bignum one = { { 1 } };
    const uint32_t zero[P256_WORDS] = { 0 };
    struct crypto_bignum e;
    uint32_t xm[P256_WORDS], y2[P256_WORDS], y[P256_WORDS];
    if (m256_from_bytes(xm, x, &p256_p)) return -1;
    curve_rhs(y2, xm);
    set_words(&e, p256_p.m);
    (void)crypto_bignum_add(&e, &one, &e);
    (void)crypto_bignum_rshift(&e, 2, &e);  /* p = 3 mod 4: the root of a square is its power (p + 1) / 4 */
    power(y, y2, &e, &p256_p);
    m256_to_bytes(pub + P256_LEN, y, &p256_p);
    if ((pub[2 * P256_LEN - 1] & 1) != y_odd) {
        m256_sub_p(y, zero, y);
        m256_to_bytes(pub + P256_LEN, y, &p256_p);
    }
    os_memcpy(pub, x, P256_LEN);
    return point_check(xm, y) ? -1 : 0;
}

/* --- ECDH (OWE) ------------------------------------------------------------------ */

struct crypto_ecdh *crypto_ecdh_init(int group)
{
    if (group != GROUP_P256) return NULL;
    struct crypto_ecdh *k = os_zalloc(sizeof(*k));
    int made = k ? p256_gen_keypair(k->priv, k->pub) : P256_SUCCESS;
    wipe_ladder();
    if (made != P256_SUCCESS) {
        crypto_ecdh_deinit(k);
        return NULL;
    }
    return k;
}

void crypto_ecdh_deinit(struct crypto_ecdh *ecdh)
{
    if (ecdh) bn_wipe(ecdh, sizeof(*ecdh));
    os_free(ecdh);
}

struct wpabuf *crypto_ecdh_get_pubkey(struct crypto_ecdh *ecdh, int y)
{
    return wpabuf_alloc_copy(ecdh->pub, y ? sizeof(ecdh->pub) : P256_LEN);
}

/* The shared secret, or NULL. Without y (OWE, RFC 8110, 4.4) either root gives the same one. */
struct wpabuf *crypto_ecdh_set_peerkey(struct crypto_ecdh *ecdh, int inc_y, const u8 *key, size_t len)
{
    uint8_t peer[2 * P256_LEN], secret[P256_LEN];
    if (len != (inc_y ? sizeof(peer) : P256_LEN)) return NULL;
    if (inc_y) os_memcpy(peer, key, sizeof(peer));
    else if (decompress(peer, key, 0)) return NULL;
    struct wpabuf *out = NULL;
    int done = p256_ecdh_shared_secret(secret, ecdh->priv, peer);
    wipe_ladder();
    if (done == P256_SUCCESS) out = wpabuf_alloc_copy(secret, sizeof(secret));
    bn_wipe(secret, sizeof(secret));
    return out;
}

size_t crypto_ecdh_prime_len(struct crypto_ecdh *ecdh)
{
    return ecdh ? P256_LEN : 0;
}

/* --- The public key and the signature of SAE-PK ------------------------------------ */

/* SubjectPublicKeyInfo of a P-256 key (RFC 5480), up to the first byte of the point, whose form follows. */
static const uint8_t k_spki_alg[] = {
    0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02, 0x01, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07,
};
#define DER_SEQUENCE   0x30
#define DER_INTEGER    0x02
#define DER_BIT_STRING 0x03
#define SPKI_POINT     (2 + sizeof(k_spki_alg) + 3)  /* the two headers, the algorithm, no unused bits */

struct crypto_ec_key *crypto_ec_key_parse_pub(const u8 *der, size_t der_len)
{
    if (der_len <= SPKI_POINT) return NULL;
    const uint8_t *bits = der + 2 + sizeof(k_spki_alg), *point = der + SPKI_POINT;
    const size_t point_len = der_len - SPKI_POINT;
    if (point_len != 1 + P256_LEN && point_len != 1 + 2 * P256_LEN) return NULL;
    if (der[0] != DER_SEQUENCE || der[1] != der_len - 2 || os_memcmp(der + 2, k_spki_alg, sizeof(k_spki_alg)) ||
        bits[0] != DER_BIT_STRING || bits[1] != 1 + point_len || bits[2] != 0) return NULL;

    struct crypto_ec_key *k = os_zalloc(sizeof(*k));
    if (!k) return NULL;
    int bad;
    if (point_len == 1 + 2 * P256_LEN) {
        uint32_t x[P256_WORDS], y[P256_WORDS];
        os_memcpy(k->pub, point + 1, sizeof(k->pub));
        bad = point[0] != 0x04 || point_from_bytes(x, y, k->pub);
    } else {
        bad = (point[0] != 0x02 && point[0] != 0x03) || decompress(k->pub, point + 1, point[0] & 1);
    }
    if (!bad) return k;
    os_free(k);
    return NULL;
}

void crypto_ec_key_deinit(struct crypto_ec_key *key)
{
    os_free(key);
}

int crypto_ec_key_group(struct crypto_ec_key *key)
{
    return key ? GROUP_P256 : -1;
}

/* A DER INTEGER of at most 256 bits at *pos, right-aligned into out. */
static int der_scalar(const u8 **pos, const u8 *end, uint8_t out[P256_LEN])
{
    const u8 *p = *pos;
    if (end - p < 3 || p[0] != DER_INTEGER || p[1] == 0 || p[1] > P256_LEN + 1 || p[1] > end - p - 2) return -1;
    size_t len = p[1];
    p += 2;
    if (p[0] & 0x80 || (len > 1 && p[0] == 0 && !(p[1] & 0x80))) return -1;  /* negative, or not the shortest form */
    *pos = p + len;
    if (p[0] == 0) p++, len--;
    if (len > P256_LEN) return -1;
    os_memset(out, 0, P256_LEN - len);
    os_memcpy(out + P256_LEN - len, p, len);
    return 0;
}

int crypto_ec_key_verify_signature(struct crypto_ec_key *key, const u8 *data, size_t len, const u8 *sig, size_t sig_len)
{
    uint8_t rs[2 * P256_LEN];
    const u8 *p = sig + 2, *end = sig + sig_len;
    if (sig_len < 2 || sig[0] != DER_SEQUENCE || sig[1] != sig_len - 2 || der_scalar(&p, end, rs) ||
        der_scalar(&p, end, rs + P256_LEN) || p != end) return -1;
    return p256_ecdsa_verify(rs, key->pub, data, len) == P256_SUCCESS;
}
