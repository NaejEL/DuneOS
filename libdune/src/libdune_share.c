/*
 * libdune — read-only per-app data, looked up SD first then flash.
 *
 * A translation unit of its own so that only the apps calling
 * duneos_share_path() or duneos_share_dir() link it, and so that the host
 * suite can compile it with stat() as its only dependency. It allocates
 * nothing and keeps no static buffer: it is safe in any run mode.
 */

#include <duneos/libdune.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#define SD_ROOT    "/sd/share/"
#define FLASH_ROOT "/share/"

static bool is_component(const char *s)
{
    return s[0] != '\0' && strchr(s, '/') == NULL &&
           strcmp(s, ".") != 0 && strcmp(s, "..") != 0;
}

static bool is_relative_path(const char *s)
{
    for (;;) {
        size_t n = strcspn(s, "/");
        if (n == 0 || (n == 1 && s[0] == '.') || (n == 2 && s[0] == '.' && s[1] == '.'))
            return false;
        if (s[n] == '\0') return true;
        s += n + 1;
    }
}

static int check_args(const char *app, char *out, size_t outsz)
{
    if (!out || outsz == 0) return -EINVAL;
    out[0] = '\0';
    if (!app || !is_component(app)) return -EINVAL;
    return 0;
}

/* Writes "<root><app>[/<file>]" into out and stats it. */
static bool exists_as(const char *root, const char *app, const char *file,
                      char *out, bool want_dir)
{
    size_t rl = strlen(root), al = strlen(app);
    memcpy(out, root, rl);
    memcpy(out + rl, app, al);
    size_t len = rl + al;
    if (file) {
        out[len++] = '/';
        size_t fl = strlen(file);
        memcpy(out + len, file, fl);
        len += fl;
    }
    out[len] = '\0';

    struct stat st;
    if (stat(out, &st) != 0) return false;
    return want_dir ? S_ISDIR(st.st_mode) : S_ISREG(st.st_mode);
}

static size_t longest(const char *app, const char *file)
{
    return sizeof(SD_ROOT) - 1 + strlen(app) + (file ? 1 + strlen(file) : 0) + 1;
}

int duneos_share_path(const char *app, const char *file, char *out, size_t outsz)
{
    int rc = check_args(app, out, outsz);
    if (rc < 0) return rc;
    if (!file || !is_relative_path(file)) return -EINVAL;
    if (outsz < longest(app, file)) return -ENAMETOOLONG;

    if (exists_as(SD_ROOT, app, file, out, false)) return 0;
    if (exists_as(FLASH_ROOT, app, file, out, false)) return 0;
    out[0] = '\0';
    return -ENOENT;
}

int duneos_share_dir(const char *app, int index, char *out, size_t outsz)
{
    int rc = check_args(app, out, outsz);
    if (rc < 0) return rc;
    if (index < 0) return -EINVAL;
    if (outsz < longest(app, NULL)) return -ENAMETOOLONG;

    static const char *const roots[] = { SD_ROOT, FLASH_ROOT };
    int seen = 0;
    for (size_t i = 0; i < sizeof(roots) / sizeof(roots[0]); i++) {
        if (!exists_as(roots[i], app, NULL, out, true)) continue;
        if (seen++ == index) return 0;
    }
    out[0] = '\0';
    return -ENOENT;
}
