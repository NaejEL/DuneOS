#include "duneos/shadow.h"

#include <string.h>

#include "duneos/sha512.h"

/* The hash of no password, with the work of a real one: a failed lookup runs against this. */
#define DUMMY_HASH "$6$0000000000000000$"

int shadow_verify(const char *text, size_t len, const char *user, const char *pw)
{
    char hash[SHADOW_HASH_MAX], got[SHA512CRYPT_OUT_MAX];
    int known = shadow_lookup(text, len, user, hash, sizeof(hash)) == 0;
    if (!known) memcpy(hash, DUMMY_HASH, sizeof(DUMMY_HASH));

    int rc = sha512crypt(pw, hash, got, sizeof(got));
    if (rc != 0) {
        /* a hash of another scheme, or a password over the bound: still one computation's work */
        sha512crypt("", DUMMY_HASH, got, sizeof(got));
        memset(got, 0, sizeof(got));
        memset(hash, 0, sizeof(hash));
        return 0;
    }
    size_t hl = strlen(hash), gl = strlen(got);
    unsigned diff = (unsigned)(hl ^ gl) | (known ? 0u : 1u);
    for (size_t i = 0; i < SHADOW_HASH_MAX; i++) {
        unsigned a = i < hl ? (unsigned char)hash[i] : 0, b = i < gl ? (unsigned char)got[i] : 0;
        diff |= a ^ b;
    }
    memset(got, 0, sizeof(got));
    memset(hash, 0, sizeof(hash));
    return diff == 0;
}
