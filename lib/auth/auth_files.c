#include "duneos/auth_files.h"

#include "duneos/shadow.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int path_of(char *out, size_t cap, const char *root, const char *p)
{
    int n = snprintf(out, cap, "%s%s", root, p);
    return n > 0 && (size_t)n < cap ? 0 : -ENAMETOOLONG;
}

static int load_one(const char *path, char *buf, size_t cap, size_t *len)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return errno == ENOENT ? -ENOENT : -(errno ? errno : EIO);
    size_t n = 0;
    int rc = 0;
    for (;;) {
        ssize_t r = read(fd, buf + n, cap - 1 - n);
        if (r < 0) { rc = -(errno ? errno : EIO); break; }
        if (r == 0) break;
        n += (size_t)r;
        if (n >= cap - 1) {
            char c;
            if (read(fd, &c, 1) > 0) rc = -EFBIG;
            break;
        }
    }
    close(fd);
    if (rc != 0) return rc;
    buf[n] = '\0';
    *len   = n;
    return 0;
}

int auth_shadow_load(const char *root, char *buf, size_t cap, size_t *len)
{
    char p[96];
    if (path_of(p, sizeof(p), root, AUTH_SHADOW_DATA) != 0) return -ENAMETOOLONG;
    int rc = load_one(p, buf, cap, len);
    if (rc != -ENOENT) return rc;
    if (path_of(p, sizeof(p), root, AUTH_SHADOW_ETC) != 0) return -ENAMETOOLONG;
    return load_one(p, buf, cap, len);
}

static int write_file(const char *path, const char *text, size_t len)
{
    char tmp[104];
    if (snprintf(tmp, sizeof(tmp), "%s.tmp", path) >= (int)sizeof(tmp)) return -ENAMETOOLONG;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -(errno ? errno : EIO);
    ssize_t w = write(fd, text, len);
    int e = errno;
    int c = close(fd);
    if (w != (ssize_t)len || c != 0) {
        unlink(tmp);
        return w < 0 ? -(e ? e : EIO) : -ENOSPC;
    }
    if (rename(tmp, path) != 0) {
        e = errno ? errno : EIO;
        unlink(tmp);
        return -e;
    }
    return 0;
}

int auth_shadow_store(const char *root, const char *text, size_t len)
{
    char dir[96], p[96];
    if (len > SHADOW_FILE_MAX) return -EFBIG;
    if (path_of(dir, sizeof(dir), root, "/data/etc") != 0) return -ENAMETOOLONG;
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return -(errno ? errno : EIO);

    if (path_of(p, sizeof(p), root, AUTH_SHADOW_DATA) != 0) return -ENAMETOOLONG;
    int rc = write_file(p, text, len);
    if (rc != 0) return rc;

    if (path_of(p, sizeof(p), root, AUTH_PASSWD_DATA) != 0) return -ENAMETOOLONG;
    int have = open(p, O_RDONLY);
    if (have >= 0) {
        close(have);
    } else {
        static const char line[] = "root:x:0:0:root:/:/bin/sh\n";
        write_file(p, line, sizeof(line) - 1);
    }
    return 0;
}
