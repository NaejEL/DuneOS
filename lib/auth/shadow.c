#include "duneos/shadow.h"
#include "duneos/sha512.h"

#include <errno.h>
#include <string.h>

static const char *line_end(const char *p, const char *end)
{
    while (p < end && *p != '\n') p++;
    return p;
}

static int field_eq(const char *s, size_t n, const char *user)
{
    return strlen(user) == n && memcmp(s, user, n) == 0;
}

int shadow_lookup(const char *text, size_t len, const char *user, char *hash, size_t cap)
{
    const char *end = text + len;
    for (const char *l = text; l < end;) {
        const char *e = line_end(l, end);
        const char *c1 = memchr(l, ':', (size_t)(e - l));
        if (c1 && field_eq(l, (size_t)(c1 - l), user)) {
            const char *h = c1 + 1;
            const char *c2 = memchr(h, ':', (size_t)(e - h));
            size_t hn = (size_t)((c2 ? c2 : e) - h);
            if (hn == 0 || h[0] == '!' || h[0] == '*') return -EACCES;
            if (hn >= cap) return -ENAMETOOLONG;
            memcpy(hash, h, hn);
            hash[hn] = '\0';
            return 0;
        }
        l = e < end ? e + 1 : end;
    }
    return -ENOENT;
}

static int b64_char(char c)
{
    return c == '.' || c == '/' || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z');
}

/* $6$[rounds=N$]salt$ followed by the 86 characters of the digest, nothing after. */
static int complete_sha512_hash(const char *h)
{
    if (strncmp(h, "$6$", 3) != 0) return 0;
    h += 3;
    if (strncmp(h, "rounds=", 7) == 0) {
        const char *r = h + 7;
        unsigned long v = 0;
        int digits = 0;
        for (; *r >= '0' && *r <= '9' && digits < 6; r++, digits++) v = v * 10 + (unsigned long)(*r - '0');
        if (digits == 0 || *r != '$') return 0;
        if (v < SHA512CRYPT_ROUNDS_MIN || v > SHA512CRYPT_ROUNDS_MAX) return 0;
        h = r + 1;
    }
    const char *d = strchr(h, '$');
    if (!d || d == h || d - h > 16) return 0;
    for (const char *q = h; q < d; q++)
        if (!b64_char(*q)) return 0;
    d++;
    if (strlen(d) != 86) return 0;
    for (int i = 0; i < 86; i++)
        if (!b64_char(d[i])) return 0;
    return 1;
}

int shadow_has_password(const char *text, size_t len, const char *user)
{
    char h[SHADOW_HASH_MAX];
    return shadow_lookup(text, len, user, h, sizeof(h)) == 0 && complete_sha512_hash(h);
}

static int bad_field(const char *s)
{
    return strpbrk(s, ":\r\n") != NULL || *s == '\0';
}

static int put_days(char *o, long days)
{
    if (days < 0) return 0;
    char d[12];
    int n = 0;
    do { d[n++] = (char)('0' + days % 10); days /= 10; } while (days && n < 11);
    int k = 0;
    while (n) o[k++] = d[--n];
    return k;
}

int shadow_set(const char *old, size_t old_len, const char *user, const char *hash, long days,
               char *out, size_t cap)
{
    if (bad_field(user) || bad_field(hash)) return -EINVAL;
    size_t o = 0;
    const char *end = old + old_len;
    for (const char *l = old; l < end;) {
        const char *e = line_end(l, end);
        const char *c1 = memchr(l, ':', (size_t)(e - l));
        int mine = c1 && field_eq(l, (size_t)(c1 - l), user);
        size_t n = (size_t)(e - l);
        if (!mine && n) {
            if (o + n + 1 > cap) return -ENOSPC;
            memcpy(out + o, l, n);
            o += n;
            out[o++] = '\n';
        }
        l = e < end ? e + 1 : end;
    }
    char tail[16];
    size_t dn = (size_t)put_days(tail, days);
    size_t need = strlen(user) + 1 + strlen(hash) + 1 + dn + sizeof(":0:99999:7:::\n") - 1;
    if (o + need + 1 > cap) return -ENOSPC;
    memcpy(out + o, user, strlen(user)); o += strlen(user);
    out[o++] = ':';
    memcpy(out + o, hash, strlen(hash)); o += strlen(hash);
    out[o++] = ':';
    memcpy(out + o, tail, dn); o += dn;
    memcpy(out + o, ":0:99999:7:::\n", 14); o += 14;
    out[o] = '\0';
    return (int)o;
}
