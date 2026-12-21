/*
 * nfc_names — see <duneos/nfc_names.h>.
 */

#include "duneos/nfc_names.h"

#include <errno.h>
#include <string.h>

static int name_char_ok(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
        || (c >= '0' && c <= '9') || c == '_' || c == '-';
}

int nfc_name_sanitize(const char *in, char *out, size_t cap)
{
    if (!in || !out || cap == 0) return -EINVAL;
    size_t k = 0;
    for (; *in && k < NFC_NAME_MAX && k + 1 < cap; in++)
        if (name_char_ok(*in)) out[k++] = *in;
    out[k] = '\0';
    return k ? (int)k : -EINVAL;
}

int nfc_name_default(const nfc_dev_t *d, char *out, size_t cap)
{
    static const char H[] = "0123456789ABCDEF";
    char raw[64];
    size_t k = 0;
    for (const char *t = nfc_type_name(d->type); *t && k < 24; t++)
        raw[k++] = *t == ' ' ? '_' : *t;
    if (nfc_type_is_classic(d->type)) {
        raw[k++] = '_';
        for (const char *t = nfc_classic_size_name(d->type); *t; t++) raw[k++] = *t;
    }
    raw[k++] = '_';
    for (size_t i = 0; i < d->uid_len && k + 2 < sizeof(raw); i++) {
        raw[k++] = H[d->uid[i] >> 4];
        raw[k++] = H[d->uid[i] & 15];
    }
    raw[k] = '\0';
    return nfc_name_sanitize(raw, out, cap);
}

int nfc_name_path(const char *dir, const char *name, char *out, size_t cap)
{
    size_t dl = strlen(dir), nl = strlen(name);
    if (dl + 1 + nl + 4 + 1 > cap) return -ENAMETOOLONG;
    memcpy(out, dir, dl);
    out[dl] = '/';
    memcpy(out + dl + 1, name, nl);
    memcpy(out + dl + 1 + nl, ".nfc", 5);
    return 0;
}

int nfc_name_unique(const nfc_names_ops_t *ops, const char *dir, const char *base,
                    char *out, size_t cap)
{
    char path[NFC_PATH_MAX];
    char root[NFC_NAME_MAX + 1];
    int n = nfc_name_sanitize(base, root, sizeof(root));
    if (n < 0) return n;
    if (cap < NFC_NAME_MAX + 1) return -ENOBUFS;

    for (unsigned i = 1; i < 1000; i++) {
        char cand[NFC_NAME_MAX + 1];
        if (i == 1) {
            memcpy(cand, root, (size_t)n + 1);
        } else {
            char suf[8];
            size_t sl = 0;
            suf[sl++] = '_';
            char t[5];
            int tk = 0;
            for (unsigned v = i; v; v /= 10) t[tk++] = (char)('0' + v % 10);
            while (tk) suf[sl++] = t[--tk];
            suf[sl] = '\0';
            size_t keep = (size_t)n;
            if (keep + sl > NFC_NAME_MAX) keep = NFC_NAME_MAX - sl;
            memcpy(cand, root, keep);
            memcpy(cand + keep, suf, sl + 1);
        }
        int rc = nfc_name_path(dir, cand, path, sizeof(path));
        if (rc < 0) return rc;
        rc = ops->exists(ops->ctx, path);
        if (rc < 0) return rc;
        if (rc == 0) {
            memcpy(out, cand, strlen(cand) + 1);
            return 0;
        }
    }
    return -EEXIST;
}

int nfc_name_rename(const nfc_names_ops_t *ops, const char *dir, const char *from,
                    const char *to)
{
    char clean[NFC_NAME_MAX + 1];
    char a[NFC_PATH_MAX], b[NFC_PATH_MAX];
    int n = nfc_name_sanitize(to, clean, sizeof(clean));
    if (n < 0) return n;
    int rc = nfc_name_path(dir, from, a, sizeof(a));
    if (rc < 0) return rc;
    rc = nfc_name_path(dir, clean, b, sizeof(b));
    if (rc < 0) return rc;
    if (strcmp(a, b) == 0) return 0;
    rc = ops->exists(ops->ctx, b);
    if (rc < 0) return rc;
    if (rc > 0) return -EEXIST;
    return ops->rename(ops->ctx, a, b);
}
