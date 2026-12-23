#pragma once

/*
 * wget (BusyBox subset): `wget [-q] [-O <file>|-O -] [-T <sec>] <url>`. The flag parser,
 * the default file name and the exit mapping are pure; the transfer and the file go
 * through wg_env_t, which the host suite fakes (tests/host/test_wget.c).
 */

#include <stdbool.h>
#include <stddef.h>

#define WG_DEFAULT_TIMEOUT_S 30
#define WG_NAME_MAX 64

typedef struct {
    bool        quiet;
    const char *out;        /* NULL: the URL's last component; "-": stdout */
    int         timeout_s;
    const char *url;
    char        bad;        /* the unknown option letter of a refused command line, else 0 */
} wg_opts_t;

#define WG_USAGE "usage: wget [-q] [-O <file>|-O -] [-T <sec>] <url>"

/* 0, or -EINVAL for an unknown flag, a missing argument, a bad -T or no URL. */
int wg_parse(int argc, char **argv, wg_opts_t *o);

/* The last path component of the URL (query and fragment dropped), or "index.html". */
void wg_default_name(const char *url, char *out, size_t cap);

#define WG_HOST_MAX 64

/* Room for the longest stderr line: the BusyBox connect sentence (36 characters) with
 * a host of WG_HOST_MAX - 1, "): " and the longest libc text of a connect failure. */
#define WG_MSG_MAX 160

/* The host part of the URL, as written (the address of a numeric URL), cut to cap. */
void wg_host(const char *url, char *out, size_t cap);

/* The exit code of a finished transfer (rc from httpc_get, the HTTP status): 0 for a 2xx,
 * 1 otherwise, with the stderr line in msg. A failed connect reads as BusyBox prints it:
 * "wget: can't connect to remote host (<host>): <libc text>". */
int wg_exit(int rc, int status, const char *host, char *msg, size_t cap);

typedef int (*wg_body_fn)(const void *data, size_t len, void *ctx);

typedef struct {
    void *ctx;
    int  (*get)(void *ctx, const char *url, int timeout_ms, wg_body_fn fn, void *fn_ctx, int *status);
    /* A file descriptor to write, or -errno. */
    int  (*open_out)(void *ctx, const char *path);
    int  (*write_out)(void *ctx, int fd, const void *data, size_t len);
    void (*close_out)(void *ctx, int fd);
    void (*remove_out)(void *ctx, const char *path);
    void (*out)(void *ctx, const void *data, size_t len);   /* stdout */
    void (*err)(void *ctx, const char *line);               /* stderr, one line */
} wg_env_t;

/* The whole command; returns the exit code. */
int wg_run(const wg_opts_t *o, const wg_env_t *env);
