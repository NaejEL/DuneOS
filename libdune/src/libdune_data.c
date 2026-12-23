/*
 * libdune — per-app writable state paths (DATA-01).
 *
 * A translation unit of its own so that only the apps calling
 * duneos_data_path() or duneos_data_path_lookup() link the duneos_fs_info
 * reference, and so that the host suite can compile it without the
 * __duneos_api_ptr dispatch of the others.
 */

#include <duneos/libdune.h>
#include <errno.h>
#include <string.h>
#include <sys/stat.h>

int duneos_fs_info(const char *path, uint64_t *total, uint64_t *freeb);

#define DATA_ROOT "/data"

static bool is_component(const char *s)
{
    return s[0] != '\0' && strchr(s, '/') == NULL &&
           strcmp(s, ".") != 0 && strcmp(s, "..") != 0;
}

/* The checks and the path both callers share; leaves out = "/data/<app>". */
static int data_dir(const char *app_name, const char *file, char *out, size_t outsz)
{
    if (!out || outsz == 0) return -EINVAL;
    out[0] = '\0';
    if (!app_name || !is_component(app_name)) return -EINVAL;
    if (file && !is_component(file)) return -EINVAL;

    size_t app_len = strlen(app_name);
    size_t dir_len = sizeof(DATA_ROOT) - 1 + 1 + app_len;
    size_t full_len = dir_len + (file ? 1 + strlen(file) : 0);
    if (full_len >= outsz) return -ENAMETOOLONG;

    /* With /data unmounted the path falls through to the sysbin root, which
     * the next `dbt system flash` erases: refuse rather than write there. */
    uint64_t total, freeb;
    int rc = duneos_fs_info(DATA_ROOT, &total, &freeb);
    if (rc < 0) return rc;

    memcpy(out, DATA_ROOT "/", sizeof(DATA_ROOT));
    memcpy(out + sizeof(DATA_ROOT), app_name, app_len);
    out[dir_len] = '\0';
    return 0;
}

static void append_file(char *out, const char *file)
{
    if (!file) return;
    size_t dir_len = strlen(out);
    out[dir_len] = '/';
    memcpy(out + dir_len + 1, file, strlen(file) + 1);
}

int duneos_data_path(const char *app_name, const char *file, char *out, size_t outsz)
{
    int rc = data_dir(app_name, file, out, outsz);
    if (rc < 0) return rc;

    if (mkdir(out, 0755) != 0) {
        if (errno != EEXIST) {
            rc = errno ? -errno : -EIO;
            out[0] = '\0';
            return rc;
        }
        /* EEXIST is also what a regular file in the directory's place gives. */
        struct stat st;
        if (stat(out, &st) != 0 || !S_ISDIR(st.st_mode)) {
            out[0] = '\0';
            return -ENOTDIR;
        }
    }

    append_file(out, file);
    return 0;
}

int duneos_data_path_lookup(const char *app_name, const char *file, char *out, size_t outsz)
{
    int rc = data_dir(app_name, file, out, outsz);
    if (rc < 0) return rc;

    struct stat st;
    if (stat(out, &st) != 0) {
        rc = errno ? -errno : -EIO;
        out[0] = '\0';
        return rc;
    }
    if (!S_ISDIR(st.st_mode)) {
        out[0] = '\0';
        return -ENOTDIR;
    }

    append_file(out, file);
    return 0;
}

int duneos_conf_find(const char *daemon, const char *file, const char *etc_path,
                     char *out, size_t outsz)
{
    if (!out || outsz == 0 || !etc_path) return -EINVAL;

    struct stat st;
    if (duneos_data_path_lookup(daemon, file, out, outsz) == 0 &&
        stat(out, &st) == 0 && S_ISREG(st.st_mode))
        return 0;

    out[0] = '\0';
    if (stat(etc_path, &st) != 0 || !S_ISREG(st.st_mode)) return -ENOENT;
    size_t n = strlen(etc_path);
    if (n >= outsz) return -ENAMETOOLONG;
    memcpy(out, etc_path, n + 1);
    return 0;
}
