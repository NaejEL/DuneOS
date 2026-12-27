/*
 * hostap's hash functions (crypto.h, sha1.h) over DuneOS's SHA engine contract. HMAC, the PRFs and the KDFs above them
 * are hostap's own files.
 */
#include "utils/includes.h"
#include "utils/common.h"
#include "crypto/crypto.h"
#include "crypto/sha1.h"

#include "duneos/hal_crypto.h"

#define BLOCK_WORDS (DUNEOS_SHA_BLOCK_LEN / sizeof(uint32_t))
#define LEN_FIELD   sizeof(uint64_t)  /* FIPS 180-4, 5.1.1: the message length in bits, at the end of the last block */

typedef union {
    uint32_t w[BLOCK_WORDS];
    uint8_t  b[DUNEOS_SHA_BLOCK_LEN];
} block_t;

typedef struct {
    uint32_t     state[DUNEOS_SHA256_LEN / sizeof(uint32_t)];
    block_t      block;
    uint64_t     bytes;
    duneos_sha_t alg;
} hash_t;

/* FIPS 180-4, 5.3.1 and 5.3.3, as bytes. */
static const uint8_t k_sha1_iv[DUNEOS_SHA1_LEN] = {
    0x67, 0x45, 0x23, 0x01, 0xef, 0xcd, 0xab, 0x89, 0x98, 0xba, 0xdc, 0xfe, 0x10, 0x32, 0x54, 0x76, 0xc3, 0xd2, 0xe1, 0xf0,
};
static const uint8_t k_sha256_iv[DUNEOS_SHA256_LEN] = {
    0x6a, 0x09, 0xe6, 0x67, 0xbb, 0x67, 0xae, 0x85, 0x3c, 0x6e, 0xf3, 0x72, 0xa5, 0x4f, 0xf5, 0x3a,
    0x51, 0x0e, 0x52, 0x7f, 0x9b, 0x05, 0x68, 0x8c, 0x1f, 0x83, 0xd9, 0xab, 0x5b, 0xe0, 0xcd, 0x19,
};

static void hash_start(hash_t *h, duneos_sha_t alg)
{
    h->alg = alg;
    h->bytes = 0;
    if (alg == DUNEOS_SHA1) os_memcpy(h->state, k_sha1_iv, sizeof(k_sha1_iv));
    else os_memcpy(h->state, k_sha256_iv, sizeof(k_sha256_iv));
}

static void hash_add(hash_t *h, const uint8_t *data, size_t len)
{
    while (len > 0) {
        size_t at = (size_t)(h->bytes % DUNEOS_SHA_BLOCK_LEN);
        size_t n = DUNEOS_SHA_BLOCK_LEN - at;
        if (n > len) n = len;
        os_memcpy(h->block.b + at, data, n);
        h->bytes += n;
        data += n;
        len -= n;
        if (at + n == DUNEOS_SHA_BLOCK_LEN) duneos_hal_sha_blocks(h->alg, h->state, h->block.w, 1);
    }
}

static void put_bit_length(block_t *block, uint64_t bytes)
{
    WPA_PUT_BE64(block->b + DUNEOS_SHA_BLOCK_LEN - LEN_FIELD, bytes * 8);
}

static void hash_end(hash_t *h, uint8_t *out, size_t out_len)
{
    size_t at = (size_t)(h->bytes % DUNEOS_SHA_BLOCK_LEN);
    h->block.b[at++] = 0x80;
    if (at > DUNEOS_SHA_BLOCK_LEN - LEN_FIELD) {
        os_memset(h->block.b + at, 0, DUNEOS_SHA_BLOCK_LEN - at);
        duneos_hal_sha_blocks(h->alg, h->state, h->block.w, 1);
        at = 0;
    }
    os_memset(h->block.b + at, 0, DUNEOS_SHA_BLOCK_LEN - at);
    put_bit_length(&h->block, h->bytes);
    duneos_hal_sha_blocks(h->alg, h->state, h->block.w, 1);
    os_memcpy(out, h->state, out_len);
    forced_memzero(h, sizeof(*h));
}

static int hash_vector(duneos_sha_t alg, size_t count, const u8 *addr[], const size_t *len, u8 *mac, size_t mac_len)
{
    hash_t h;
    hash_start(&h, alg);
    duneos_hal_sha_open();
    for (size_t i = 0; i < count; i++)
        hash_add(&h, addr[i], len[i]);
    hash_end(&h, mac, mac_len);
    duneos_hal_sha_close();
    return 0;
}

int sha1_vector(size_t num_elem, const u8 *addr[], const size_t *len, u8 *mac)
{
    return hash_vector(DUNEOS_SHA1, num_elem, addr, len, mac, DUNEOS_SHA1_LEN);
}

int sha256_vector(size_t num_elem, const u8 *addr[], const size_t *len, u8 *mac)
{
    return hash_vector(DUNEOS_SHA256, num_elem, addr, len, mac, DUNEOS_SHA256_LEN);
}

/* --- PBKDF2-HMAC-SHA1 (RFC 8018, 5.2) ---------------------------------------
 * hostap's own version hashes the padded passphrase again in each of the 4096 rounds; the state after it is the same
 * every time, so keeping it halves the work. */

typedef struct {
    uint32_t inner[DUNEOS_SHA1_LEN / sizeof(uint32_t)];  /* after the passphrase xor ipad */
    uint32_t outer[DUNEOS_SHA1_LEN / sizeof(uint32_t)];  /* after the passphrase xor opad */
    block_t  text;                                       /* a digest and the padding of a 64 + 20 byte message */
} prf_t;

static void prf_key(prf_t *p, const uint8_t *key, size_t len)
{
    block_t pad;
    os_memset(pad.b, 0x36, sizeof(pad.b));
    for (size_t i = 0; i < len; i++) pad.b[i] ^= key[i];
    os_memcpy(p->inner, k_sha1_iv, sizeof(p->inner));
    duneos_hal_sha_blocks(DUNEOS_SHA1, p->inner, pad.w, 1);
    for (size_t i = 0; i < BLOCK_WORDS; i++) pad.w[i] ^= 0x36363636u ^ 0x5c5c5c5cu;
    os_memcpy(p->outer, k_sha1_iv, sizeof(p->outer));
    duneos_hal_sha_blocks(DUNEOS_SHA1, p->outer, pad.w, 1);
    forced_memzero(&pad, sizeof(pad));

    os_memset(&p->text, 0, sizeof(p->text));
    p->text.b[DUNEOS_SHA1_LEN] = 0x80;
    put_bit_length(&p->text, DUNEOS_SHA_BLOCK_LEN + DUNEOS_SHA1_LEN);
}

/* text's first 20 bytes := the outer hash of what they hold. */
static void prf_outer(prf_t *p)
{
    uint32_t state[DUNEOS_SHA1_LEN / sizeof(uint32_t)];
    os_memcpy(state, p->outer, sizeof(state));
    duneos_hal_sha_blocks(DUNEOS_SHA1, state, p->text.w, 1);
    os_memcpy(p->text.w, state, sizeof(state));
}

int pbkdf2_sha1(const char *passphrase, const u8 *ssid, size_t ssid_len, int iterations, u8 *buf, size_t buflen)
{
    const size_t pass_len = os_strlen(passphrase);
    if (pass_len > DUNEOS_SHA_BLOCK_LEN || iterations < 1) return -1;  /* a WPA passphrase has at most 63 */

    prf_t p;
    uint32_t sum[DUNEOS_SHA1_LEN / sizeof(uint32_t)];
    duneos_hal_sha_open();
    prf_key(&p, (const uint8_t *)passphrase, pass_len);
    for (uint32_t count = 1; buflen > 0; count++) {
        hash_t h = { .alg = DUNEOS_SHA1, .bytes = DUNEOS_SHA_BLOCK_LEN };
        uint8_t count_be[sizeof(count)];
        WPA_PUT_BE32(count_be, count);
        os_memcpy(h.state, p.inner, sizeof(p.inner));
        hash_add(&h, ssid, ssid_len);
        hash_add(&h, count_be, sizeof(count_be));
        hash_end(&h, p.text.b, DUNEOS_SHA1_LEN);
        prf_outer(&p);
        os_memcpy(sum, p.text.w, sizeof(sum));

        for (int i = 1; i < iterations; i++) {
            uint32_t state[DUNEOS_SHA1_LEN / sizeof(uint32_t)];
            os_memcpy(state, p.inner, sizeof(state));
            duneos_hal_sha_blocks(DUNEOS_SHA1, state, p.text.w, 1);
            os_memcpy(p.text.w, state, sizeof(state));
            prf_outer(&p);
            for (size_t w = 0; w < sizeof(sum) / sizeof(sum[0]); w++) sum[w] ^= p.text.w[w];
        }

        size_t n = buflen < sizeof(sum) ? buflen : sizeof(sum);
        os_memcpy(buf, sum, n);
        buf += n;
        buflen -= n;
    }
    duneos_hal_sha_close();
    forced_memzero(&p, sizeof(p));
    forced_memzero(sum, sizeof(sum));
    return 0;
}
