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
#include <sys/stat.h>
#include <unistd.h>

#define PREFS_MAX   1024
#define KEY_MAX     31
#define VAL_MAX     63
#define NEW_LINE_MAX (KEY_MAX + 2 + VAL_MAX + 1)
#define DATA_ROOT   "/data"
#define PREFS_DIR   DATA_ROOT "/settings"
#define PREFS_PATH  PREFS_DIR "/prefs"
#define PREFS_TMP   PREFS_PATH ".tmp"

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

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
    const char *val;
    size_t      val_n;
} pref_line_t;

/* Finds the first well-formed line for a valid key; ls/le delimit the whole
 * line, le including its newline. A line is well formed when the key is
 * followed by ':' and the trimmed value fits VAL_MAX. */
static bool find_key(const char *buf, size_t n, const char *key, size_t *ls, size_t *le,
                     pref_line_t *pl)
{
    size_t klen = strlen(key);
    size_t pos = 0;
    while (pos < n) {
        size_t end = pos;
        while (end < n && buf[end] != '\n') end++;
        size_t next = end < n ? end + 1 : end;
        if (end - pos > klen && buf[pos + klen] == ':' && memcmp(buf + pos, key, klen) == 0) {
            size_t i = pos + klen + 1;
            while (i < end && buf[i] == ' ') i++;
            size_t e = end;
            while (e > i && (buf[e - 1] == '\r' || buf[e - 1] == ' ')) e--;
            if (e - i <= VAL_MAX) {
                *ls = pos;
                *le = next;
                pl->val = buf + i;
                pl->val_n = e - i;
                return true;
            }
        }
        pos = next;
    }
    return false;
}

static int err_of_errno(void)
{
    return errno > 0 ? -errno : -EIO;
}

/* duneos_data_path("settings", "prefs") and its _lookup twin, without their
 * checks on the two constant components. Both fail without /data, rather than
 * write to the sysbin root a later flash erases. */
static int prefs_mounted(void)
{
    uint64_t total, freeb;
    return duneos_fs_info(DATA_ROOT, &total, &freeb);
}

static int prefs_dir_check(void)
{
    struct stat st;
    if (stat(PREFS_DIR, &st) != 0) return err_of_errno();
    return S_ISDIR(st.st_mode) ? 0 : -ENOTDIR;
}

/* Reads the whole file into buf (cap >= PREFS_MAX + 1). The kernel refuses a
 * read() into a buffer outside the app's own data pool, which is where a
 * malloc lands in an app with no heap_size, so the bytes pass through a small
 * stack chunk first. */
static int slurp(const char *path, char *buf, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return err_of_errno();
    char chunk[128];
    size_t n = 0;
    int rc = 0;
    while (n < PREFS_MAX + 1) {
        size_t want = PREFS_MAX + 1 - n;
        if (want > sizeof(chunk)) want = sizeof(chunk);
        ssize_t r = read(fd, chunk, want);
        if (r < 0) { rc = err_of_errno(); break; }
        if (r == 0) break;
        memcpy(buf + n, chunk, (size_t)r);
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

    int rc = prefs_mounted();
    if (rc == 0) rc = prefs_dir_check();
    if (rc < 0) return rc;

    char *buf = malloc(PREFS_MAX + 1);
    if (!buf) return -ENOMEM;

    size_t n = 0;
    rc = slurp(PREFS_PATH, buf, &n);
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

    int rc = prefs_mounted();
    if (rc < 0) return rc;
    if (mkdir(PREFS_DIR, 0755) != 0) {
        if (errno != EEXIST) return err_of_errno();
        rc = prefs_dir_check();
        if (rc < 0) return rc;
    }

    char *buf = malloc(PREFS_MAX + NEW_LINE_MAX + 2);
    if (!buf) return -ENOMEM;

    size_t n = 0;
    rc = slurp(PREFS_PATH, buf, &n);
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

    int fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { rc = err_of_errno(); goto out; }
    rc = write_all(fd, buf, n);
    if (close(fd) != 0 && rc == 0) rc = err_of_errno();
    if (rc == 0 && rename(PREFS_TMP, PREFS_PATH) != 0) rc = err_of_errno();
    if (rc != 0) unlink(PREFS_TMP);

out:
    free(buf);
    return rc;
}
