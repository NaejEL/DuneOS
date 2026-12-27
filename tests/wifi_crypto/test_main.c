/* Known answers for the WiFi supplicant's cryptography, run through hostap's own functions on DuneOS's back end: on
 * the PC with a model of the engines, and on the ESP32-S3's emulated engines (run.py). */
#include "utils/includes.h"
#include "utils/common.h"
#include "utils/wpabuf.h"
#include "common/defs.h"
#include "common/sae.h"
#include "common/wpa_common.h"
#include "crypto/aes.h"
#include "crypto/aes_siv.h"
#include "crypto/aes_wrap.h"
#include "crypto/crypto.h"
#include "crypto/sha1.h"
#include "crypto/sha256.h"

#include "duneos/hal_crypto.h"
#include "ref.h"
#include "test_main.h"

int t_checks, t_failed;

static void check(int ok, const char *what, int line)
{
    t_checks++;
    if (ok) return;
    t_failed++;
    test_printf("FAILED line %d: %s\n", line, what);
}
#define CHECK(x) check(!!(x), #x, __LINE__)

/* --- Text of a case ------------------------------------------------------------- */

#define FIELDS     9
#define FIELD_LEN  300

typedef struct {
    uint8_t b[FIELD_LEN];
    size_t  len;
} field_t;

static int nibble(char c) { return c <= '9' ? c - '0' : c - 'a' + 10; }

static size_t unhex(const char *s, uint8_t *out)
{
    size_t n = 0;
    if (*s == '.') return 0;
    for (; *s && *s != ' '; s += 2) out[n++] = (uint8_t)(nibble(s[0]) << 4 | nibble(s[1]));
    return n;
}

static const char *word(const char *line, int i)
{
    while (i-- > 0) {
        while (*line && *line != ' ') line++;
        if (*line) line++;
    }
    return line;
}

static field_t s_f[FIELDS];
static const field_t *hex(const char *line, int i)
{
    s_f[i].len = unhex(word(line, i), s_f[i].b);
    return &s_f[i];
}
static int op_is(const char *line, const char *op) { size_t n = strlen(op); return !strncmp(line, op, n) && line[n] == ' '; }

/* --- Big numbers and points ------------------------------------------------------- */

static struct crypto_bignum *bn(const field_t *f)
{
    struct crypto_bignum *n = crypto_bignum_init_set(f->b, f->len);
    CHECK(n);
    return n;
}

static int bn_is(const struct crypto_bignum *n, const char *text)
{
    uint8_t want[48], got[48];
    size_t len = unhex(text, want);
    return crypto_bignum_to_bin(n, got, sizeof(got), len) == (int)len && !memcmp(want, got, len);
}

static struct crypto_ec *s_ec;

static struct crypto_ec_point *point(const field_t *f)
{
    static const uint8_t zero[64];
    return memcmp(f->b, zero, 64) ? crypto_ec_point_from_bin(s_ec, f->b) : crypto_ec_point_init(s_ec);
}

static int point_is(const struct crypto_ec_point *p, const char *text)
{
    uint8_t want[64], got[64];
    static const uint8_t zero[64];
    unhex(text, want);
    if (!memcmp(want, zero, 64)) return crypto_ec_point_is_at_infinity(s_ec, p) && crypto_ec_point_to_bin(s_ec, p, got, got + 32) < 0;
    return !crypto_ec_point_to_bin(s_ec, p, got, got + 32) && !memcmp(want, got, 64) && crypto_ec_point_is_on_curve(s_ec, p);
}

static int number_case(const char *l)
{
    static const char *const ops[] = { "mod", "inv", "leg", "ysq", "exp", "mul", "adm", "add", "sub", "cmp", "shr" };
    size_t op = 0;
    while (op < ARRAY_SIZE(ops) && !op_is(l, ops[op])) op++;
    if (op == ARRAY_SIZE(ops)) return 0;
    struct crypto_bignum *a = bn(hex(l, 1)), *b = NULL, *m = NULL, *r = crypto_bignum_init();
    const char *want = word(l, op == 2 || op == 3 ? 2 : op == 4 || op == 5 || op == 6 ? 4 : 3);
    int ret = 0, scalar = 0, value = 0;
    if (op != 2 && op != 3 && op != 10) b = bn(hex(l, 2));
    if (op == 4 || op == 5 || op == 6) m = bn(hex(l, 3));
    switch (op) {
    case 0: ret = crypto_bignum_mod(a, b, r); break;
    case 1: ret = crypto_bignum_inverse(a, b, r); break;
    case 2: value = crypto_bignum_legendre(a, crypto_ec_get_prime(s_ec)); scalar = 1; break;
    case 3: crypto_bignum_deinit(r, 1); r = crypto_ec_point_compute_y_sqr(s_ec, a); break;
    case 4: ret = crypto_bignum_exptmod(a, b, m, r); break;
    case 5: ret = crypto_bignum_mulmod(a, b, m, r); break;
    case 6: ret = crypto_bignum_addmod(a, b, m, r); break;
    case 7: ret = crypto_bignum_add(a, b, r); break;
    case 8: ret = crypto_bignum_sub(a, b, r); break;
    case 9: value = crypto_bignum_cmp(a, b); scalar = 1; break;
    case 10: ret = crypto_bignum_rshift(a, atoi(word(l, 2)), r); break;
    }
    if (scalar) CHECK(value == atoi(want));
    else if (*want == '-') CHECK(ret < 0);
    else CHECK(ret == 0 && bn_is(r, want));
    if (ret == 0 && op >= 4 && op <= 8) {  /* the result in place of an operand */
        struct crypto_bignum *c = bn(hex(l, 1));
        if (op == 4) CHECK(!crypto_bignum_exptmod(c, b, m, c) && bn_is(c, want));
        if (op == 5) CHECK(!crypto_bignum_mulmod(b, c, m, c) && bn_is(c, want));
        if (op == 7) CHECK(!crypto_bignum_add(b, c, c) && bn_is(c, want));
        crypto_bignum_deinit(c, 1);
    }
    crypto_bignum_deinit(a, 1);
    crypto_bignum_deinit(b, 1);
    crypto_bignum_deinit(m, 1);
    crypto_bignum_deinit(r, 1);
    return 1;
}

static int point_case(const char *l)
{
    if (op_is(l, "smul")) {
        struct crypto_ec_point *q = point(hex(l, 1)), *r = crypto_ec_point_init(s_ec);
        struct crypto_bignum *k = bn(hex(l, 2));
        const char *want = word(l, 3);
        int ret = crypto_ec_point_mul(s_ec, q, k, r);
        CHECK(*want == '-' ? ret < 0 && crypto_ec_point_is_at_infinity(s_ec, r) : ret == 0 && point_is(r, want));
        if (ret == 0) CHECK(!crypto_ec_point_mul(s_ec, q, k, q) && point_is(q, want));
        crypto_ec_point_deinit(q, 1);
        crypto_ec_point_deinit(r, 1);
        crypto_bignum_deinit(k, 1);
    } else if (op_is(l, "padd")) {
        struct crypto_ec_point *a = point(hex(l, 1)), *b = point(hex(l, 2)), *r = crypto_ec_point_init(s_ec);
        const char *want = word(l, 3);
        CHECK(!crypto_ec_point_add(s_ec, a, b, r) && point_is(r, want));
        CHECK(!crypto_ec_point_add(s_ec, a, b, a) && point_is(a, want));
        crypto_ec_point_deinit(a, 1);
        a = point(hex(l, 1));
        CHECK(!crypto_ec_point_add(s_ec, a, b, b) && point_is(b, want));
        CHECK(crypto_ec_point_cmp(s_ec, b, r) == 0);
        crypto_ec_point_deinit(a, 1);
        crypto_ec_point_deinit(b, 1);
        crypto_ec_point_deinit(r, 1);
    } else if (op_is(l, "pbin")) {
        struct crypto_ec_point *p = crypto_ec_point_from_bin(s_ec, hex(l, 1)->b);
        CHECK((p != NULL) == (*word(l, 2) == '1'));
        crypto_ec_point_deinit(p, 1);
    } else {
        return 0;
    }
    return 1;
}

/* --- Wycheproof --------------------------------------------------------------------- */

struct crypto_ecdh { uint8_t priv[32], pub[64]; };  /* as in crypto_p256.c, to give a key */

/* The verdict of a case against what the file says of it. */
static void verdict(int accepted, char expected, const char *line)
{
    int ok = expected == '?' || accepted == (expected == '1');
    check(ok, line, __LINE__);
}

static int wycheproof_case(const char *l)
{
    if (op_is(l, "ecdh")) {
        const field_t *pub = hex(l, 1), *priv = hex(l, 2), *want = hex(l, 3);
        struct crypto_ecdh k = { 0 };
        memcpy(k.priv, priv->b, 32);
        int whole = pub->len == 65 && pub->b[0] == 4;
        struct wpabuf *z = whole ? crypto_ecdh_set_peerkey(&k, 1, pub->b + 1, 64) : NULL;
        int ok = z && wpabuf_len(z) == want->len && !memcmp(wpabuf_head(z), want->b, want->len);
        if (whole) verdict(ok, *word(l, 4), l);
        if (ok) {  /* OWE sends x alone */
            struct wpabuf *x = crypto_ecdh_set_peerkey(&k, 0, pub->b + 1, 32);
            CHECK(x && !memcmp(wpabuf_head(x), want->b, 32));
            wpabuf_clear_free(x);
        }
        wpabuf_clear_free(z);
    } else if (op_is(l, "ecdsa")) {
        const field_t *der = hex(l, 1), *msg = hex(l, 2), *sig = hex(l, 3);
        const u8 *addr[] = { msg->b };
        uint8_t digest[32];
        struct crypto_ec_key *k = crypto_ec_key_parse_pub(der->b, der->len);
        CHECK(k && crypto_ec_key_group(k) == 19);
        sha256_vector(1, addr, &msg->len, digest);
        verdict(crypto_ec_key_verify_signature(k, digest, 32, sig->b, sig->len) == 1, *word(l, 4), l);
        if (*word(l, 4) == '1' && sig->b[3] == 32) {  /* a zero in front of r that DER does not want */
            uint8_t longer[80] = { 0x30, (uint8_t)(sig->b[1] + 1), 0x02, 33, 0 };
            memcpy(longer + 5, sig->b + 4, sig->len - 4);
            CHECK(crypto_ec_key_verify_signature(k, digest, 32, longer, sig->len + 1) == -1);
        }
        uint8_t packed[59];  /* the compressed form, the one of SAE-PK */
        memcpy(packed, der->b, 26);
        packed[1] = 57;
        packed[24] = 34;
        packed[26] = 2 | (der->b[der->len - 1] & 1);
        memcpy(packed + 27, der->b + 27, 32);
        struct crypto_ec_key *c = crypto_ec_key_parse_pub(packed, sizeof(packed));
        CHECK(c && !memcmp(c, k, 64));
        crypto_ec_key_deinit(c);
        packed[26] = 4;
        CHECK(!crypto_ec_key_parse_pub(packed, sizeof(packed)));
        CHECK(!crypto_ec_key_parse_pub(der->b, der->len - 1));
        crypto_ec_key_deinit(k);
    } else if (op_is(l, "cmac")) {
        const field_t *key = hex(l, 1), *msg = hex(l, 2), *tag = hex(l, 3);
        uint8_t mac[16];
        CHECK(!omac1_aes_128(key->b, msg->b, msg->len, mac));
        verdict(!memcmp(mac, tag->b, 16), *word(l, 4), l);
    } else if (op_is(l, "unwrap")) {
        const field_t *key = hex(l, 1), *msg = hex(l, 2), *ct = hex(l, 3);
        uint8_t out[FIELD_LEN];
        int n = (int)ct->len / 8 - 1;
        int ok = !aes_unwrap(key->b, key->len, n, ct->b, out) && msg->len == ct->len - 8 && !memcmp(out, msg->b, msg->len);
        verdict(ok, *word(l, 4), l);
        if (ok) CHECK(!aes_wrap(key->b, key->len, n, msg->b, out) && !memcmp(out, ct->b, ct->len));
    } else if (op_is(l, "ccm")) {
        const field_t *k = hex(l, 1), *iv = hex(l, 2), *aad = hex(l, 3), *msg = hex(l, 4), *ct = hex(l, 5), *tag = hex(l, 6);
        uint8_t out[FIELD_LEN], auth[16];
        int ok = !aes_ccm_ad(k->b, k->len, iv->b, tag->len, ct->b, ct->len, aad->b, aad->len, tag->b, out) &&
                 !memcmp(out, msg->b, msg->len);
        verdict(ok, *word(l, 7), l);
        if (ok) CHECK(!aes_ccm_ae(k->b, k->len, iv->b, tag->len, msg->b, msg->len, aad->b, aad->len, out, auth) &&
                      !memcmp(out, ct->b, ct->len) && !memcmp(auth, tag->b, tag->len));
    } else if (op_is(l, "siv")) {
        const field_t *k = hex(l, 1), *aad = hex(l, 2), *ct = hex(l, 3), *msg = hex(l, 4);
        const u8 *ad[] = { aad->b };
        uint8_t out[FIELD_LEN];
        if (ct->len < 16) return 1;
        int ok = !aes_siv_decrypt(k->b, k->len, ct->b, ct->len, 1, ad, &aad->len, out) && !memcmp(out, msg->b, msg->len);
        verdict(ok, *word(l, 5), l);
    } else if (op_is(l, "hs1") || op_is(l, "hs256")) {
        const field_t *k = hex(l, 1), *msg = hex(l, 2), *tag = hex(l, 3);
        uint8_t mac[32];
        CHECK(!(l[2] == '1' ? hmac_sha1 : hmac_sha256)(k->b, k->len, msg->b, msg->len, mac));
        verdict(!memcmp(mac, tag->b, tag->len), *word(l, 4), l);
    } else if (op_is(l, "pbkdf2")) {
        field_t *pw = (field_t *)hex(l, 1);
        const field_t *salt = hex(l, 2), *dk = hex(l, 4);
        uint8_t out[FIELD_LEN];
        pw->b[pw->len] = 0;
        int ret = pbkdf2_sha1((const char *)pw->b, salt->b, salt->len, atoi(word(l, 3)), out, dk->len);
        if (pw->len > 64) CHECK(ret < 0);
        else CHECK(!ret && !memcmp(out, dk->b, dk->len));
    } else {
        return 0;
    }
    return 1;
}

/* --- Hashes and AES ------------------------------------------------------------------ */

static void same(const uint8_t *got, const char *want, const char *what, int line)
{
    uint8_t w[64];
    size_t n = unhex(want, w);
    check(!memcmp(got, w, n), what, line);
}
#define SAME(got, want) same(got, want, #got, __LINE__)

static void test_known(void)
{
    uint8_t out[64], long_a[1000];
    const u8 *a1[1];
    size_t l1[1];

    /* FIPS 180-4 examples (NIST CSRC): one block, two blocks, a million "a" */
    a1[0] = (const u8 *)"abc", l1[0] = 3;
    sha1_vector(1, a1, l1, out);
    SAME(out, "a9993e364706816aba3e25717850c26c9cd0d89d");
    sha256_vector(1, a1, l1, out);
    SAME(out, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    a1[0] = (const u8 *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", l1[0] = 56;
    sha1_vector(1, a1, l1, out);
    SAME(out, "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    sha256_vector(1, a1, l1, out);
    SAME(out, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    l1[0] = 0;
    sha256_vector(1, a1, l1, out);
    SAME(out, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    memset(long_a, 'a', sizeof(long_a));
    static const u8 *am[1000];
    static size_t lm[1000];
    for (int i = 0; i < 1000; i++) am[i] = long_a, lm[i] = 1000;
    sha1_vector(1000, am, lm, out);
    SAME(out, "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
    sha256_vector(1000, am, lm, out);
    SAME(out, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    /* FIPS 197, C.1 and C.3 */
    uint8_t key[32], pt[16], ct[16];
    for (int i = 0; i < 32; i++) key[i] = (uint8_t)i;
    for (int i = 0; i < 16; i++) pt[i] = (uint8_t)(i * 0x11);
    void *c = aes_encrypt_init(key, 16);
    aes_encrypt(c, pt, ct);
    aes_encrypt_deinit(c);
    SAME(ct, "69c4e0d86a7b0430d8cdb78070b4c55a");
    c = aes_encrypt_init(key, 32);
    aes_encrypt(c, pt, ct);
    aes_encrypt_deinit(c);
    SAME(ct, "8ea2b7ca516745bfeafc49904b496089");
    c = aes_decrypt_init(key, 32);
    aes_decrypt(c, ct, ct);
    aes_decrypt_deinit(c);
    CHECK(!memcmp(ct, pt, 16));
    CHECK(!aes_encrypt_init(key, 24) && !aes_encrypt_init(key, 0));

    /* IEEE 802.11-2020, J.4: passphrase to PSK, then the pairwise key derivation from the third. */
    uint8_t pmk[32], prf[64];
    CHECK(!pbkdf2_sha1("password", (const u8 *)"IEEE", 4, 4096, pmk, 32));
    SAME(pmk, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e");
    CHECK(!pbkdf2_sha1("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", (const u8 *)"ZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZZ", 32, 4096, pmk, 32));
    SAME(pmk, "becb93866bb8c3832cb777c2f559807c8c59afcb6eae734885001300a981cc62");
    CHECK(!pbkdf2_sha1("ThisIsAPassword", (const u8 *)"ThisIsASSID", 11, 4096, pmk, 32));
    SAME(pmk, "0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af");
    struct wpa_ptk ptk;
    static const u8 aa[6] = { 0xa0, 0xa1, 0xa1, 0xa3, 0xa4, 0xa5 }, spa[6] = { 0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb5 };
    uint8_t snonce[32], anonce[32];
    unhex("c0c1c2c3c4c5c6c7c8c9d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5", snonce);
    unhex("e0e1e2e3e4e5e6e7e8e9f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405", anonce);
    CHECK(!wpa_pmk_to_ptk(pmk, 32, "Pairwise key expansion", spa, aa, snonce, anonce, &ptk, WPA_KEY_MGMT_PSK, WPA_CIPHER_CCMP));
    SAME(ptk.kck, "379f9852d0199236b94e407ce4c00ec8");
    SAME(ptk.kek, "47c9edc01c2c6e5b4910caddfb3e51a7");
    SAME(ptk.tk, "b2360c79e9710fdd58bea93deaf06599");
    CHECK(!wpa_pmk_to_ptk(pmk, 32, "Pairwise key expansion", spa, aa, snonce, anonce, &ptk, WPA_KEY_MGMT_SAE, WPA_CIPHER_CCMP));
    memcpy(prf, ptk.kck, 16);
    memcpy(prf + 16, ptk.kek, 16);
    memcpy(prf + 32, ptk.tk, 16);
    SAME(prf, PTK_SHA256);
}

/* Every length and alignment of up to three pieces, the engine against the software. */
static void test_random(int rounds)
{
    static uint8_t data[420];
    for (int i = 0; i < rounds; i++) {
        uint8_t got[32], want[32], block[64];
        CHECK(!os_get_random(data, sizeof(data)));
        size_t at = data[0] % 8, len = (size_t)i % 300, cut = len ? data[1] % (len + 1) : 0;
        const u8 *addr[] = { data + at, data + at + cut };
        const size_t lens[] = { cut, len - cut };
        for (int alg = 0; alg < 2; alg++) {
            uint32_t h[8];
            const char *iv = alg ? "6a09e667bb67ae853c6ef372a54ff53a510e527f9b05688c1f83d9ab5be0cd19"
                                 : "67452301efcdab8998badcfe10325476c3d2e1f0";
            unhex(iv, (uint8_t *)h);
            for (size_t b = 0; b < (len + 8) / 64 + 1; b++) {
                memset(block, 0, 64);
                for (size_t k = 0; k < 64; k++) {
                    size_t p = b * 64 + k;
                    if (p < len) block[k] = data[at + p];
                    else if (p == len) block[k] = 0x80;
                }
                if (b == (len + 8) / 64) WPA_PUT_BE32(block + 60, (u32)len * 8);
                if (alg) ref_sha256_block(h, block);
                else ref_sha1_block(h, block);
            }
            memcpy(want, h, 32);
            if (alg) sha256_vector(2, addr, lens, got);
            else sha1_vector(2, addr, lens, got);
            CHECK(!memcmp(got, want, alg ? 32 : 20));
        }
        size_t key_len = i & 1 ? 16 : 32;
        uint8_t raw[16 + 8], back[16 + 8];
        void *e = aes_encrypt_init(data + at, key_len), *d = aes_decrypt_init(data + at, key_len);
        CHECK(e && d);
        aes_encrypt(e, data + 50 + at, raw + at);
        ref_aes_block(data + at, key_len, false, data + 50 + at, want);
        CHECK(!memcmp(raw + at, want, 16));
        aes_decrypt(d, raw + at, back + (at ^ 3));
        CHECK(!memcmp(back + (at ^ 3), data + 50 + at, 16));
        aes_encrypt_deinit(e);
        aes_decrypt_deinit(d);
    }
}

/* --- SAE ------------------------------------------------------------------------------- */

#include "sae_vectors.h"  /* IEEE 802.11-2020, Annex J.10 */

static void test_sae_vectors(void)
{
    struct sae_data sae;
    uint8_t xy[64];
    memset(&sae, 0, sizeof(sae));
    struct wpabuf *buf = wpabuf_alloc(500);
    CHECK(!sae_set_group(&sae, 19));
    CHECK(sae_set_group(&sae, 20) && sae_set_group(&sae, 15) && !sae_set_group(&sae, 19));
    CHECK(!sae_prepare_commit(k_addr1, k_addr2, (const u8 *)k_pw, strlen(k_pw), &sae));
    crypto_bignum_deinit(sae.tmp->sae_rand, 1);
    sae.tmp->sae_rand = crypto_bignum_init_set(k_rand, 32);
    struct crypto_bignum *mask = crypto_bignum_init_set(k_mask, 32);
    CHECK(!crypto_bignum_add(sae.tmp->sae_rand, mask, sae.tmp->own_commit_scalar));
    CHECK(!crypto_bignum_mod(sae.tmp->own_commit_scalar, sae.tmp->order, sae.tmp->own_commit_scalar));
    CHECK(!crypto_ec_point_mul(sae.tmp->ec, sae.tmp->pwe_ecc, mask, sae.tmp->own_commit_element_ecc));
    CHECK(!crypto_ec_point_invert(sae.tmp->ec, sae.tmp->own_commit_element_ecc));
    CHECK(!sae_write_commit(&sae, buf, NULL, NULL));
    CHECK(wpabuf_len(buf) == sizeof(k_commit) && !memcmp(wpabuf_head(buf), k_commit, sizeof(k_commit)));
    CHECK(!sae_parse_commit(&sae, k_peer_commit, sizeof(k_peer_commit), NULL, NULL, NULL, 0));
    CHECK(!sae_process_commit(&sae));
    CHECK(!memcmp(sae.tmp->kck, k_kck, 32) && !memcmp(sae.pmk, k_pmk, 32) && !memcmp(sae.pmkid, k_pmkid, 16));
    crypto_bignum_deinit(mask, 1);
    sae_clear_data(&sae);
    wpabuf_free(buf);

    int groups[] = { 19, 0 };
    struct sae_pt *pt = sae_derive_pt(groups, (const u8 *)k_ssid, strlen(k_ssid), (const u8 *)k_pw, strlen(k_pw), k_pwid);
    CHECK(pt);
    struct crypto_ec_point *pwe = pt ? sae_derive_pwe_from_pt_ecc(pt, k_addr1b, k_addr2b) : NULL;
    CHECK(pwe && !crypto_ec_point_to_bin(pt->ec, pwe, xy, xy + 32) && !memcmp(xy, k_pwe_x, 32) && !memcmp(xy + 32, k_pwe_y, 32));
    crypto_ec_point_deinit(pwe, 1);
    sae_deinit_pt(pt);
}

static int commit_accepted(const uint8_t *commit, size_t len)
{
    struct sae_data sae;
    memset(&sae, 0, sizeof(sae));
    int groups[] = { 19, 0 };
    CHECK(!sae_set_group(&sae, 19));
    CHECK(!sae_prepare_commit(k_addr1, k_addr2, (const u8 *)k_pw, strlen(k_pw), &sae));
    int ok = !sae_parse_commit(&sae, commit, len, NULL, NULL, groups, 0) && !sae_process_commit(&sae);
    sae_clear_data(&sae);
    return ok;
}

static void test_sae_refusals(void)
{
    uint8_t c[98];
    const size_t scalar = 2, x = 34, y = 66;
    static const char n_hex[] = "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551";
    static const char p_hex[] = "ffffffff00000001000000000000000000000000ffffffffffffffffffffffff";
#define FRESH() memcpy(c, k_peer_commit, sizeof(c))
    FRESH(); CHECK(commit_accepted(c, sizeof(c)));
    FRESH(); memset(c + scalar, 0, 32); CHECK(!commit_accepted(c, sizeof(c)));                  /* zero scalar */
    FRESH(); memset(c + scalar, 0, 32); c[x - 1] = 1; CHECK(!commit_accepted(c, sizeof(c)));    /* one */
    FRESH(); unhex(n_hex, c + scalar); CHECK(!commit_accepted(c, sizeof(c)));                   /* the order */
    FRESH(); memset(c + scalar, 0xff, 32); CHECK(!commit_accepted(c, sizeof(c)));               /* above it */
    FRESH(); c[y + 31] ^= 1; CHECK(!commit_accepted(c, sizeof(c)));                             /* off the curve */
    FRESH(); memset(c + x, 0, 64); CHECK(!commit_accepted(c, sizeof(c)));                       /* infinity's stand-in */
    FRESH(); unhex(p_hex, c + x); CHECK(!commit_accepted(c, sizeof(c)));                        /* x = p */
    FRESH(); memset(c + x, 0xff, 32); CHECK(!commit_accepted(c, sizeof(c)));
    FRESH(); CHECK(!commit_accepted(c, sizeof(c) - 1));                                         /* cut short */
    FRESH(); c[0] = 20; CHECK(!commit_accepted(c, sizeof(c)));                                  /* another group */
}

/* Two stations with the same password agree; with another password, or a changed confirm, they do not. */
static void test_sae_exchange(int h2e, int same_password)
{
    struct sae_data s[2];
    struct wpabuf *commit[2], *confirm[2];
    int groups[] = { 19, 0 };
    memset(s, 0, sizeof(s));
    for (int i = 0; i < 2; i++) {
        const char *pw = i && !same_password ? "another password" : "a password of a test";
        const u8 *own = i ? k_addr2 : k_addr1, *peer = i ? k_addr1 : k_addr2;
        CHECK(!sae_set_group(&s[i], 19));
        if (h2e) {
            struct sae_pt *pt = sae_derive_pt(groups, (const u8 *)k_ssid, strlen(k_ssid), (const u8 *)pw, strlen(pw), NULL);
            CHECK(pt && !sae_prepare_commit_pt(&s[i], pt, own, peer, NULL, NULL));
            sae_deinit_pt(pt);
        } else {
            CHECK(!sae_prepare_commit(own, peer, (const u8 *)pw, strlen(pw), &s[i]));
        }
        commit[i] = wpabuf_alloc(500);
        confirm[i] = wpabuf_alloc(100);
        CHECK(!sae_write_commit(&s[i], commit[i], NULL, NULL));
        s[i].state = SAE_COMMITTED;
    }
    for (int i = 0; i < 2; i++) {
        CHECK(!sae_parse_commit(&s[i], wpabuf_head(commit[!i]), wpabuf_len(commit[!i]), NULL, NULL, groups, h2e));
        CHECK(!sae_process_commit(&s[i]));
        sae_write_confirm(&s[i], confirm[i]);
    }
    for (int i = 0; i < 2; i++) {
        int ok = !sae_check_confirm(&s[i], wpabuf_head(confirm[!i]), wpabuf_len(confirm[!i]));
        CHECK(ok == same_password);
        wpabuf_mhead_u8(confirm[!i])[10] ^= 1;
        CHECK(sae_check_confirm(&s[i], wpabuf_head(confirm[!i]), wpabuf_len(confirm[!i])));
    }
    CHECK((memcmp(s[0].pmk, s[1].pmk, 32) == 0) == same_password);
    for (int i = 0; i < 2; i++) {
        sae_clear_data(&s[i]);
        wpabuf_free(commit[i]);
        wpabuf_free(confirm[i]);
    }
}

static void test_owe(void)
{
    CHECK(!crypto_ecdh_init(20));
    for (int i = 0; i < 4; i++) {
        struct crypto_ecdh *a = crypto_ecdh_init(19), *b = crypto_ecdh_init(19);
        struct wpabuf *pa = crypto_ecdh_get_pubkey(a, 0), *pb = crypto_ecdh_get_pubkey(b, 0);
        CHECK(wpabuf_len(pa) == 32 && wpabuf_len(pb) == 32);
        struct wpabuf *za = crypto_ecdh_set_peerkey(a, 0, wpabuf_head(pb), 32), *zb = crypto_ecdh_set_peerkey(b, 0, wpabuf_head(pa), 32);
        CHECK(za && zb && wpabuf_len(za) == 32 && !memcmp(wpabuf_head(za), wpabuf_head(zb), 32));
        CHECK(!crypto_ecdh_set_peerkey(a, 0, wpabuf_head(pb), 31));
        CHECK(!crypto_ecdh_set_peerkey(a, 1, wpabuf_head(pb), 32));
        uint8_t off[32];  /* x = p - 1 is on no point of the curve */
        unhex("ffffffff00000001000000000000000000000000fffffffffffffffffffffffe", off);
        int on = crypto_ecdh_set_peerkey(a, 0, off, 32) != NULL;
        CHECK(on == 0);
        wpabuf_free(pa); wpabuf_free(pb); wpabuf_clear_free(za); wpabuf_clear_free(zb);
        crypto_ecdh_deinit(a); crypto_ecdh_deinit(b);
    }
}

static void test_numbers(void)
{
    uint8_t big[49] = { 1 }, out[48];
    CHECK(!crypto_bignum_init_set(big, 49));
    big[0] = 0, big[1] = 1;
    struct crypto_bignum *n = crypto_bignum_init_set(big, 49), *z = crypto_bignum_init(), *one = crypto_bignum_init_uint(1);
    CHECK(n && crypto_bignum_to_bin(n, out, 47, 0) < 0 && crypto_bignum_to_bin(n, out, 48, 47) < 0);
    CHECK(crypto_bignum_to_bin(n, out, 48, 0) == 48 && crypto_bignum_to_bin(z, out, 48, 0) == 0);
    CHECK(crypto_bignum_is_zero(z) && !crypto_bignum_is_zero(n) && !crypto_bignum_is_zero(one));
    CHECK(crypto_bignum_is_one(one) && !crypto_bignum_is_one(z) && !crypto_bignum_is_one(n));
    CHECK(crypto_bignum_is_odd(one) && !crypto_bignum_is_odd(z));
    CHECK(crypto_bignum_mod(n, z, n) < 0 && crypto_bignum_mod(n, n, n) < 0);  /* modulus zero, modulus above 256 bits */
    CHECK(crypto_bignum_exptmod(one, one, one, n) < 0 && crypto_bignum_rand(one, z) < 0 && crypto_bignum_rand(z, n) < 0);
    const struct crypto_bignum *order = crypto_ec_get_order(s_ec);
    for (int i = 0; i < 50; i++) CHECK(!crypto_bignum_rand(z, order) && crypto_bignum_cmp(z, order) < 0);
    struct crypto_bignum *five = crypto_bignum_init_uint(5);
    int seen = 0;
    for (int i = 0; i < 200; i++) {
        CHECK(!crypto_bignum_rand(z, five) && crypto_bignum_cmp(z, five) < 0);
        crypto_bignum_to_bin(z, out, 48, 48);
        seen |= 1 << out[47];
    }
    CHECK(seen == 0x1f);
    crypto_bignum_deinit(five, 1); crypto_bignum_deinit(n, 1); crypto_bignum_deinit(z, 1); crypto_bignum_deinit(one, 1);
    CHECK(!crypto_ec_init(20) && !crypto_ec_init(0));
}

void test_all(const char *const *cases, size_t count, int rounds)
{
    s_ec = crypto_ec_init(19);
    test_known();
    test_random(rounds);
    test_numbers();
    for (size_t i = 0; i < count; i++)
        CHECK(number_case(cases[i]) || point_case(cases[i]) || wycheproof_case(cases[i]));
    test_owe();
    test_sae_vectors();
    test_sae_refusals();
    test_sae_exchange(0, 1);
    test_sae_exchange(1, 1);
    test_sae_exchange(1, 0);
    crypto_ec_deinit(s_ec);
}
