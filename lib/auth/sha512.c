#include "duneos/sha512.h"

#include <errno.h>
#include <string.h>

static const uint64_t K[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL,
    0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
    0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL,
    0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
    0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL,
    0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL,
    0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL,
    0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL,
    0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
    0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL,
    0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
    0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL,
    0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL,
    0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
    0xd192e819d6ef5218ULL, 0xd69906245565a910ULL,
    0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
    0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL,
    0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL,
    0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL,
    0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
    0xca273eceea26619cULL, 0xd186b8c721c0c207ULL,
    0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
    0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
    0x28db77f523047d84ULL, 0x32caab7b40c72493ULL,
    0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
    0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL,
    0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};
static const uint64_t H0[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL,
    0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL,
    0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

static uint64_t ror(uint64_t x, int n) { return (x >> n) | (x << (64 - n)); }

static void block(sha512_ctx_t *c, const uint8_t *p)
{
    uint64_t w[16];
    for (int i = 0; i < 16; i++) {
        uint64_t v = 0;
        for (int j = 0; j < 8; j++) v = (v << 8) | p[i * 8 + j];
        w[i] = v;
    }
    uint64_t a = c->h[0], b = c->h[1], cc = c->h[2], d = c->h[3];
    uint64_t e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 80; i++) {
        if (i >= 16) {
            uint64_t w15 = w[(i - 15) & 15], w2 = w[(i - 2) & 15];
            w[i & 15] += (ror(w15, 1) ^ ror(w15, 8) ^ (w15 >> 7)) + w[(i - 7) & 15] +
                         (ror(w2, 19) ^ ror(w2, 61) ^ (w2 >> 6));
        }
        uint64_t t1 = h + (ror(e, 14) ^ ror(e, 18) ^ ror(e, 41)) + ((e & f) ^ (~e & g)) + K[i] + w[i & 15];
        uint64_t t2 = (ror(a, 28) ^ ror(a, 34) ^ ror(a, 39)) + ((a & b) ^ (a & cc) ^ (b & cc));
        h = g; g = f; f = e; e = d + t1;
        d = cc; cc = b; b = a; a = t1 + t2;
    }
    c->h[0] += a; c->h[1] += b; c->h[2] += cc; c->h[3] += d;
    c->h[4] += e; c->h[5] += f; c->h[6] += g; c->h[7] += h;
}

void sha512_init(sha512_ctx_t *c)
{
    memcpy(c->h, H0, sizeof(H0));
    c->len = 0;
    c->n   = 0;
}

void sha512_update(sha512_ctx_t *c, const void *data, size_t len)
{
    const uint8_t *p = data;
    c->len += len;
    while (len) {
        size_t k = 128 - c->n < len ? 128 - c->n : len;
        memcpy(c->buf + c->n, p, k);
        c->n += k; p += k; len -= k;
        if (c->n == 128) { block(c, c->buf); c->n = 0; }
    }
}

void sha512_final(sha512_ctx_t *c, uint8_t out[64])
{
    uint64_t bits = c->len * 8;
    c->buf[c->n++] = 0x80;
    if (c->n > 112) {
        memset(c->buf + c->n, 0, 128 - c->n);
        block(c, c->buf);
        c->n = 0;
    }
    memset(c->buf + c->n, 0, 120 - c->n);
    for (int i = 0; i < 8; i++) c->buf[120 + i] = (uint8_t)(bits >> (56 - 8 * i));
    block(c, c->buf);
    for (int i = 0; i < 64; i++) out[i] = (uint8_t)(c->h[i / 8] >> (56 - 8 * (i % 8)));
    memset(c, 0, sizeof(*c));
}

static const char B64[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";

static char *b64(char *o, uint32_t w, int n)
{
    while (n-- > 0) { *o++ = B64[w & 0x3f]; w >>= 6; }
    return o;
}

static char *put_rounds(char *o, unsigned long v)
{
    char d[12];
    int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    memcpy(o, "rounds=", 7);
    o += 7;
    while (n) *o++ = d[--n];
    *o++ = '$';
    return o;
}

static void add_n(sha512_ctx_t *c, const uint8_t *s, size_t n, size_t times)
{
    while (times--) sha512_update(c, s, n);
}

static void (*s_yield)(void);

void sha512crypt_set_yield(void (*fn)(void))
{
    s_yield = fn;
}

int sha512crypt(const char *pw, const char *setting, char *out, size_t cap)
{
    if (strncmp(setting, "$6$", 3) != 0) return -EINVAL;
    setting += 3;
    unsigned long rounds = SHA512CRYPT_ROUNDS_DEFAULT;
    int custom = 0;
    if (strncmp(setting, "rounds=", 7) == 0) {
        const char *r = setting + 7;
        unsigned long v = 0;
        int digits = 0;
        for (; *r >= '0' && *r <= '9' && digits < 10; r++, digits++) v = v * 10 + (unsigned long)(*r - '0');
        if (digits == 0 || *r != '$') return -EINVAL;
        if (v < SHA512CRYPT_ROUNDS_MIN || v > SHA512CRYPT_ROUNDS_MAX) return -EINVAL;
        rounds = v;
        custom = 1;
        setting = r + 1;
    }
    size_t sl = strcspn(setting, "$");
    if (sl > SHA512CRYPT_SALT_MAX) sl = SHA512CRYPT_SALT_MAX;
    size_t pl = strlen(pw);
    if (pl > SHA512CRYPT_PW_MAX) return -E2BIG;

    const uint8_t *P = (const uint8_t *)pw, *salt = (const uint8_t *)setting;
    uint8_t a[64], b[64], dp[64], ds[64];
    sha512_ctx_t c;

    sha512_init(&c);
    sha512_update(&c, P, pl);
    sha512_update(&c, salt, sl);
    sha512_update(&c, P, pl);
    sha512_final(&c, b);

    sha512_init(&c);
    sha512_update(&c, P, pl);
    sha512_update(&c, salt, sl);
    sha512_update(&c, b, pl);
    for (size_t n = pl; n > 0; n >>= 1) {
        if (n & 1) sha512_update(&c, b, 64);
        else       sha512_update(&c, P, pl);
    }
    sha512_final(&c, a);

    sha512_init(&c);
    add_n(&c, P, pl, pl);
    sha512_final(&c, dp);

    sha512_init(&c);
    add_n(&c, salt, sl, 16u + a[0]);
    sha512_final(&c, ds);

    for (unsigned long i = 0; i < rounds; i++) {
        if (i && i % 1000 == 0 && s_yield) s_yield();
        sha512_init(&c);
        if (i & 1) sha512_update(&c, dp, pl); else sha512_update(&c, a, 64);
        if (i % 3) sha512_update(&c, ds, sl);
        if (i % 7) sha512_update(&c, dp, pl);
        if (i & 1) sha512_update(&c, a, 64); else sha512_update(&c, dp, pl);
        sha512_final(&c, a);
    }

    char tmp[SHA512CRYPT_OUT_MAX];
    char *o = tmp;
    memcpy(o, "$6$", 3); o += 3;
    if (custom) o = put_rounds(o, rounds);
    memcpy(o, salt, sl); o += sl;
    *o++ = '$';
    unsigned x = 0, y = 21, z = 42;
    for (int i = 0; i < 21; i++) {
        o = b64(o, ((uint32_t)a[x] << 16) | ((uint32_t)a[y] << 8) | a[z], 4);
        unsigned nx = y + 1, ny = z + 1, nz = x + 1;
        x = nx % 63; y = ny % 63; z = nz % 63;
    }
    o = b64(o, a[63], 2);
    *o = '\0';

    memset(a, 0, sizeof(a)); memset(b, 0, sizeof(b)); memset(dp, 0, sizeof(dp)); memset(ds, 0, sizeof(ds));
    size_t need = (size_t)(o - tmp) + 1;
    if (need > cap) { memset(tmp, 0, sizeof(tmp)); return -ERANGE; }
    memcpy(out, tmp, need);
    memset(tmp, 0, sizeof(tmp));
    return 0;
}

void sha512crypt_setting(const uint8_t rnd[SHA512CRYPT_SALT_MAX], char out[SHA512CRYPT_SALT_MAX + 5])
{
    memcpy(out, "$6$", 3);
    for (int i = 0; i < SHA512CRYPT_SALT_MAX; i++) out[3 + i] = B64[rnd[i] & 0x3f];
    out[3 + SHA512CRYPT_SALT_MAX]     = '$';
    out[3 + SHA512CRYPT_SALT_MAX + 1] = '\0';
}
