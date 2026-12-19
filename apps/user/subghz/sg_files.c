/*
 * subghz — the files under /sd/subghz: listing, chunked reading and writing of
 * Flipper ".sub" text.
 *
 * Reading goes through the chunked parser, so a file of any size costs
 * READ_CHUNK bytes of buffer and only its sample count is bounded. Writing
 * serialises through a sink into a WRITE_CHUNK buffer. A file name is kept whole
 * (".sub" included, in the case the card stores it) so a file made on a PC with
 * a name the app would not choose can still be sent, shown and deleted.
 */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sg.h"

#define READ_CHUNK      1024
#define WRITE_CHUNK     2048
#define DIR_MODE        0755

bufs_t *g_b;
int     g_nfiles;

int sg_make_dir(void)
{
    if (mkdir(DUNEOS_SUBGHZ_DIR, DIR_MODE) < 0 && errno != EEXIST) return sg_neg_errno();
    return 0;
}

int sg_read_path(const char *path, sub_meta_t *m, size_t *n)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return sg_neg_errno();
    sub_parser_t *p = malloc(sizeof(*p));
    char *chunk = malloc(READ_CHUNK);
    if (!p || !chunk) {
        free(p);
        free(chunk);
        close(fd);
        return -ENOMEM;
    }
    sub_parser_init(p, m, g_b->samples, SUB_MAX_SAMPLES);
    int rc = 0;
    for (;;) {
        ssize_t got = read(fd, chunk, READ_CHUNK);
        if (got < 0) { rc = sg_neg_errno(); break; }
        if (got == 0) break;
        sub_parser_feed(p, chunk, (size_t)got);
    }
    close(fd);
    if (rc == 0) rc = sub_parser_finish(p, n);
    free(chunk);
    free(p);
    return rc;
}

void sg_file_path(const char *file, char *out, size_t cap)
{
    snprintf(out, cap, "%s/%s", DUNEOS_SUBGHZ_DIR, file);
}

int sg_read_file(const char *file, sub_meta_t *m, size_t *n)
{
    char path[PATH_LEN];
    sg_file_path(file, path, sizeof(path));
    return sg_read_path(path, m, n);
}

typedef struct {
    int    fd;
    size_t len;
    char   buf[WRITE_CHUNK];
    int    rc;
} file_sink_t;

static int sink_flush(file_sink_t *s)
{
    size_t done = 0;
    while (s->rc == 0 && done < s->len) {
        ssize_t w = write(s->fd, s->buf + done, s->len - done);
        if (w <= 0) s->rc = sg_neg_errno();
        else done += (size_t)w;
    }
    s->len = 0;
    return s->rc;
}

static int file_sink(void *ctx, const char *b, size_t n)
{
    file_sink_t *s = ctx;
    if (s->len + n > sizeof(s->buf) && sink_flush(s) < 0) return s->rc;
    memcpy(s->buf + s->len, b, n);
    s->len += n;
    return 0;
}

int sg_save_path(const char *path, const sub_meta_t *m, size_t n)
{
    file_sink_t *s = calloc(1, sizeof(*s));
    if (!s) return -ENOMEM;
    int rc;
    s->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    if (s->fd < 0) {
        rc = sg_neg_errno();
    } else {
        rc = sub_serialize_to(m, g_b->samples, n, file_sink, s);
        if (rc == 0) rc = sink_flush(s);
        if (close(s->fd) < 0 && rc == 0) rc = sg_neg_errno();
    }
    free(s);
    return rc;
}

int sg_name_taken(void *ctx, const char *name)
{
    (void)ctx;
    char path[PATH_LEN];
    if (sub_name_path(DUNEOS_SUBGHZ_DIR, name, path, sizeof(path)) < 0) return 1;
    int fd = open(path, O_RDONLY);
    if (fd >= 0) { close(fd); return 1; }
    return errno != ENOENT;
}

int sg_save_named(const char *name, const sub_meta_t *m, size_t n)
{
    int rc = sub_name_check_new(name, sg_name_taken, NULL);
    if (rc < 0) return rc;
    if ((rc = sg_make_dir()) < 0) return rc;
    char path[PATH_LEN];
    if ((rc = sub_name_path(DUNEOS_SUBGHZ_DIR, name, path, sizeof(path))) < 0) return rc;
    return sg_save_path(path, m, n);
}

static int lower(int c)
{
    return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c;
}

static int name_cmp(const char *a, const char *b)
{
    while (*a && *b && lower((unsigned char)*a) == lower((unsigned char)*b)) {
        a++;
        b++;
    }
    return lower((unsigned char)*a) - lower((unsigned char)*b);
}

int sg_scan(void)
{
    g_nfiles = 0;
    DIR *d = opendir(DUNEOS_SUBGHZ_DIR);
    if (!d) return sg_neg_errno();
    struct dirent *e;
    while (g_nfiles < MAX_FILES && (e = readdir(d)) != NULL) {
        if (!sub_is_sub_filename(e->d_name) || strlen(e->d_name) >= FILE_LEN) continue;
        int at = g_nfiles;
        while (at > 0 && name_cmp(g_b->files[at - 1], e->d_name) > 0) {
            memcpy(g_b->files[at], g_b->files[at - 1], FILE_LEN);
            at--;
        }
        strcpy(g_b->files[at], e->d_name);
        g_nfiles++;
    }
    closedir(d);
    return 0;
}

void sg_display_name(const char *file, char *out, size_t cap)
{
    size_t len = strlen(file);
    if (len > 4) len -= 4;
    if (len >= cap) len = cap - 1;
    memcpy(out, file, len);
    out[len] = '\0';
}
