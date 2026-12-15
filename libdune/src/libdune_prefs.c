/*
 * libdune — persisted system preferences (SETTINGS-02, ADR 054).
 *
 * /data/settings/prefs holds one "key: value" per line. The whole file is held
 * in one heap block for the length of a call, so nothing large sits on the
 * caller's stack.
 */

#include <duneos/libdune.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PREFS_MAX   1024
#define KEY_MAX     31
#define VAL_MAX     63
#define NEW_LINE_MAX (KEY_MAX + 2 + VAL_MAX + 1)
#define PATH_MAX_P  48

static bool key_valid(const char *k)
{
    if (!k) return false;
    size_t n = strlen(k);
    if (n == 0 || n > KEY_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        char c = k[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.'))
            return false;
    }
    return true;
}

typedef struct {
    const char *key;
    size_t      key_n;
    const char *val;
    size_t      val_n;
} pref_line_t;

static bool parse_line(const char *s, size_t n, pref_line_t *out)
{
    size_t i = 0;
    while (i < n && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') ||
                     s[i] == '_' || s[i] == '.'))
        i++;
    if (i == 0 || i > KEY_MAX || i >= n || s[i] != ':') return false;
    out->key = s;
    out->key_n = i;
    i++;
    while (i < n && s[i] == ' ') i++;
    size_t end = n;
    while (end > i && (s[end - 1] == '\r' || s[end - 1] == ' ')) end--;
    if (end - i > VAL_MAX) return false;
    out->val = s + i;
    out->val_n = end - i;
    return true;
}

/* Finds the first well-formed line for key; ls/le delimit the whole line, le
 * including its newline. */
static bool find_key(const char *buf, size_t n, const char *key, size_t *ls, size_t *le,
                     pref_line_t *pl)
{
    size_t klen = strlen(key);
    size_t pos = 0;
    while (pos < n) {
        size_t end = pos;
        while (end < n && buf[end] != '\n') end++;
        bool nl = end < n;
        pref_line_t cur;
        if (parse_line(buf + pos, end - pos, &cur) && cur.key_n == klen &&
            memcmp(cur.key, key, klen) == 0) {
            *ls = pos;
            *le = nl ? end + 1 : end;
            *pl = cur;
            return true;
        }
        pos = nl ? end + 1 : end;
    }
    return false;
}

static int err_of_errno(void)
{
    return errno > 0 ? -errno : -EIO;
}

/* Reads the whole file into buf (cap >= PREFS_MAX + 1). */
static int slurp(const char *path, char *buf, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return err_of_errno();
    size_t n = 0;
    int rc = 0;
    while (n < PREFS_MAX + 1) {
        ssize_t r = read(fd, buf + n, PREFS_MAX + 1 - n);
        if (r < 0) { rc = err_of_errno(); break; }
        if (r == 0) break;
        n += (size_t)r;
    }
    close(fd);
    if (rc == 0 && n > PREFS_MAX) rc = -EFBIG;
    *len = n;
    return rc;
}

int duneos_pref_get(const char *key, char *out, size_t outsz)
{
    if (!out || outsz == 0) return -EINVAL;
    out[0] = '\0';
    if (!key_valid(key)) return -EINVAL;

    char path[PATH_MAX_P];
    int rc = duneos_data_path_lookup("settings", "prefs", path, sizeof path);
    if (rc < 0) return rc;

    char *buf = malloc(PREFS_MAX + 1);
    if (!buf) return -ENOMEM;

    size_t n = 0;
    rc = slurp(path, buf, &n);
    if (rc == 0) {
        size_t ls, le;
        pref_line_t pl;
        if (!find_key(buf, n, key, &ls, &le, &pl)) {
            rc = -ENOENT;
        } else if (pl.val_n >= outsz) {
            rc = -ENAMETOOLONG;
        } else {
            memcpy(out, pl.val, pl.val_n);
            out[pl.val_n] = '\0';
        }
    }
    free(buf);
    return rc;
}

static int write_all(int fd, const char *buf, size_t n)
{
    size_t done = 0;
    while (done < n) {
        ssize_t w = write(fd, buf + done, n - done);
        if (w < 0) return err_of_errno();
        if (w == 0) return -EIO;
        done += (size_t)w;
    }
    return 0;
}

int duneos_pref_set(const char *key, const char *value)
{
    if (!key_valid(key) || !value) return -EINVAL;
    size_t vlen = strlen(value);
    if (vlen > VAL_MAX || strchr(value, '\n') || strchr(value, '\r')) return -EINVAL;

    char path[PATH_MAX_P];
    int rc = duneos_data_path("settings", "prefs", path, sizeof path);
    if (rc < 0) return rc;
    char tmp[PATH_MAX_P];
    size_t plen = strlen(path);
    if (plen + 5 > sizeof tmp) return -ENAMETOOLONG;
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, ".tmp", 5);

    char *buf = malloc(PREFS_MAX + NEW_LINE_MAX + 2);
    if (!buf) return -ENOMEM;

    size_t n = 0;
    rc = slurp(path, buf, &n);
    if (rc == -ENOENT) { rc = 0; n = 0; }
    if (rc < 0) goto out;

    char line[NEW_LINE_MAX + 1];
    size_t klen = strlen(key);
    size_t llen = klen + 2 + vlen + 1;
    memcpy(line, key, klen);
    line[klen] = ':';
    line[klen + 1] = ' ';
    memcpy(line + klen + 2, value, vlen);
    line[klen + 2 + vlen] = '\n';

    size_t ls, le;
    pref_line_t pl;
    if (find_key(buf, n, key, &ls, &le, &pl)) {
        if (n - (le - ls) + llen > PREFS_MAX) { rc = -EFBIG; goto out; }
        memmove(buf + ls + llen, buf + le, n - le);
        memcpy(buf + ls, line, llen);
        n = n - (le - ls) + llen;
    } else {
        size_t lead = (n > 0 && buf[n - 1] != '\n') ? 1 : 0;
        if (n + lead + llen > PREFS_MAX) { rc = -EFBIG; goto out; }
        if (lead) buf[n++] = '\n';
        memcpy(buf + n, line, llen);
        n += llen;
    }

    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { rc = err_of_errno(); goto out; }
    rc = write_all(fd, buf, n);
    if (close(fd) != 0 && rc == 0) rc = err_of_errno();
    if (rc == 0 && rename(tmp, path) != 0) rc = err_of_errno();
    if (rc != 0) unlink(tmp);

out:
    free(buf);
    return rc;
}
