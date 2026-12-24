#pragma once

/*
 * SHA-512 and the sha512crypt password hash ($6$, the format of /etc/shadow). Pure: no I/O, no
 * heap, so the host suite compiles the shipped code (tests/host/test_auth.c). The stack of
 * sha512crypt() is about 0.45 KB plus the caller's.
 */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint64_t h[8];
    uint8_t  buf[128];
    uint64_t len;
    size_t   n;
} sha512_ctx_t;

void sha512_init(sha512_ctx_t *c);
void sha512_update(sha512_ctx_t *c, const void *data, size_t len);
void sha512_final(sha512_ctx_t *c, uint8_t out[64]);

#define SHA512CRYPT_ROUNDS_DEFAULT 5000
#define SHA512CRYPT_ROUNDS_MIN     1000  /* Linux's own floor */
#define SHA512CRYPT_ROUNDS_MAX     20000 /* about 2.8 s at 160 MHz: a file with more is not a usable hash */
#define SHA512CRYPT_PW_MAX         63    /* bytes, terminator excluded */
#define SHA512CRYPT_SALT_MAX       16
#define SHA512CRYPT_SETTING_MAX    36    /* "$6$rounds=999999999$" + salt + terminator */
#define SHA512CRYPT_OUT_MAX        128

/* Called every 1000 rounds, so the idle task gets the CPU during a hash. */
void sha512crypt_set_yield(void (*fn)(void));

/* `setting` is "$6$[rounds=N$]salt[$...]" (a full hash is a valid setting). Writes the whole hash
 * to out. 0, -EINVAL for a setting that is not $6$ or a rounds value outside ROUNDS_MIN..ROUNDS_MAX,
 * -E2BIG for a password over SHA512CRYPT_PW_MAX, -ERANGE when out is too small. */
int sha512crypt(const char *pw, const char *setting, char *out, size_t cap);

/* "$6$" + 16 salt characters + "$" from 16 random bytes. */
void sha512crypt_setting(const uint8_t rnd[SHA512CRYPT_SALT_MAX], char out[SHA512CRYPT_SALT_MAX + 5]);
