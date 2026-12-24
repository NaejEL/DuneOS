/*
 * wget's flag parser, default name, exit mapping and transfer loop
 * (apps/system/bin/wget/wget_cli.c) over a fake transfer and a fake file.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "../../apps/system/bin/wget/wget_cli.h"
#include "tassert.h"

static struct {
    int  get_rc, get_status, timeout_ms;
    char body[64];
    char url[64];
    char file[128], file_path[64];
    int  opened, closed, removed;
    char outbuf[128];
    char errbuf[256];
} f;

static int e_get(void *ctx, const char *url, int timeout_ms, wg_body_fn fn, void *fn_ctx, int *status)
{
    (void)ctx;
    snprintf(f.url, sizeof(f.url), "%s", url);
    f.timeout_ms = timeout_ms;
    *status = f.get_status;
    if (f.body[0] && fn(f.body, strlen(f.body), fn_ctx) < 0) return -EIO;
    return f.get_rc;
}

static int e_open(void *ctx, const char *path)
{
    (void)ctx;
    f.opened++;
    snprintf(f.file_path, sizeof(f.file_path), "%s", path);
    return 7;
}

static int e_write(void *ctx, int fd, const void *data, size_t len)
{
    (void)ctx; (void)fd;
    strncat(f.file, data, len);
    return 0;
}

static void e_close(void *ctx, int fd) { (void)ctx; (void)fd; f.closed++; }
static void e_remove(void *ctx, const char *path) { (void)ctx; (void)path; f.removed++; }

static void e_out(void *ctx, const void *data, size_t len)
{
    (void)ctx;
    strncat(f.outbuf, data, len);
}

static void e_err(void *ctx, const char *line)
{
    (void)ctx;
    strcat(f.errbuf, line);
    strcat(f.errbuf, "\n");
}

static const wg_env_t env = { .get = e_get, .open_out = e_open, .write_out = e_write, .close_out = e_close,
                              .remove_out = e_remove, .out = e_out, .err = e_err };

static int parse(wg_opts_t *o, int argc, char **argv) { return wg_parse(argc, argv, o); }

static void test_flags(void)
{
    wg_opts_t o;
    char *a1[] = { "wget", "-q", "-O", "-", "-T", "5", "http://h/x" };
    CHECK_INT(parse(&o, 7, a1), 0);
    CHECK(o.quiet);
    CHECK_STR(o.out, "-");
    CHECK_INT(o.timeout_s, 5);
    CHECK_STR(o.url, "http://h/x");

    char *a2[] = { "wget", "-O", "f.txt", "http://h/" };
    CHECK_INT(parse(&o, 4, a2), 0);
    CHECK_STR(o.out, "f.txt");
    CHECK(!o.quiet);
    CHECK_INT(o.timeout_s, WG_DEFAULT_TIMEOUT_S);

    char *bad1[] = { "wget" };
    char *bad2[] = { "wget", "-x", "http://h/" };
    char *bad3[] = { "wget", "-T", "0", "http://h/" };
    char *bad4[] = { "wget", "-O" };
    char *bad5[] = { "wget", "http://a/", "http://b/" };
    CHECK_INT(parse(&o, 1, bad1), -EINVAL);
    CHECK_INT(o.bad, 0);
    CHECK_INT(parse(&o, 3, bad2), -EINVAL);
    CHECK_INT(o.bad, 'x');
    CHECK_INT(parse(&o, 4, bad3), -EINVAL);
    CHECK_INT(parse(&o, 2, bad4), -EINVAL);
    CHECK_INT(parse(&o, 3, bad5), -EINVAL);
}

static void test_default_name(void)
{
    char n[WG_NAME_MAX];
    wg_default_name("http://h/a/b.txt", n, sizeof(n));
    CHECK_STR(n, "b.txt");
    wg_default_name("http://h/a/b.txt?x=1#y", n, sizeof(n));
    CHECK_STR(n, "b.txt");
    wg_default_name("http://h/", n, sizeof(n));
    CHECK_STR(n, "index.html");
    wg_default_name("http://h", n, sizeof(n));
    CHECK_STR(n, "index.html");
    wg_default_name("http://h:8080/dir/", n, sizeof(n));
    CHECK_STR(n, "index.html");
}

static void reset(void) { memset(&f, 0, sizeof(f)); }

static void test_run(void)
{
    wg_opts_t o = { .out = "-", .timeout_s = 5, .url = "http://h/" };
    reset();
    f.get_status = 200;
    snprintf(f.body, sizeof(f.body), "DuneOS web OK");
    CHECK_INT(wg_run(&o, &env), 0);
    CHECK_STR(f.outbuf, "DuneOS web OK");
    CHECK_INT(f.timeout_ms, 5000);
    CHECK_STR(f.errbuf, "");

    wg_opts_t file = { .out = NULL, .timeout_s = 5, .url = "http://h/a/page.html", .quiet = true };
    reset();
    f.get_status = 200;
    snprintf(f.body, sizeof(f.body), "hello");
    CHECK_INT(wg_run(&file, &env), 0);
    CHECK_STR(f.file_path, "page.html");
    CHECK_STR(f.file, "hello");
    CHECK_INT(f.closed, 1);
    CHECK_STR(f.errbuf, "");

    reset();
    f.get_status = 404;
    snprintf(f.body, sizeof(f.body), "not found page");
    CHECK_INT(wg_run(&file, &env), 1);
    CHECK(strstr(f.errbuf, "server returned error: 404"));
    CHECK_INT(f.removed, 1);

    reset();
    f.get_rc = -ETIMEDOUT;
    CHECK_INT(wg_run(&o, &env), 1);
    CHECK(strstr(f.errbuf, "timed out"));

    reset();
    f.get_rc = -ECONNREFUSED;
    CHECK_INT(wg_run(&o, &env), 1);
    CHECK(strstr(f.errbuf, "wget: can't connect to remote host (h): Connection refused"));
}

static void test_exit_mapping(void)
{
    char m[WG_MSG_MAX];
    CHECK_INT(wg_exit(0, 204, "h", m, sizeof(m)), 0);
    CHECK_INT(wg_exit(0, 301, "h", m, sizeof(m)), 1);
    CHECK_STR(m, "wget: server returned error: 301");
    CHECK_INT(wg_exit(-EHOSTUNREACH, 0, "10.0.0.9", m, sizeof(m)), 1);
    CHECK_STR(m, "wget: can't connect to remote host (10.0.0.9): No route to host");
    CHECK_INT(wg_exit(-ECONNREFUSED, 0, "192.168.5.1", m, sizeof(m)), 1);
    CHECK_STR(m, "wget: can't connect to remote host (192.168.5.1): Connection refused");
    CHECK_INT(wg_exit(-ECONNRESET, 0, "h", m, sizeof(m)), 1);
    CHECK_STR(m, "wget: Connection reset by peer");
    CHECK_INT(wg_exit(-ENOSPC, 0, "h", m, sizeof(m)), 1);
    CHECK_STR(m, "wget: No space left on device");
}

static void test_the_longest_connect_line_fits_its_buffer(void)
{
    char url[96] = "http://";
    char host[WG_HOST_MAX];
    memset(url + 7, 'a', 80);
    url[87] = '\0';
    wg_host(url, host, sizeof(host));
    CHECK_INT((int)strlen(host), WG_HOST_MAX - 1);
    char m[WG_MSG_MAX];
    CHECK_INT(wg_exit(-EADDRNOTAVAIL, 0, host, m, sizeof(m)), 1);
    char want[WG_MSG_MAX];
    snprintf(want, sizeof(want), "wget: can't connect to remote host (%s): Cannot assign requested address", host);
    CHECK_STR(m, want);
    CHECK((int)strlen(m) < WG_MSG_MAX - 1);
}

static void test_host_of_a_url(void)
{
    char h[WG_HOST_MAX];
    wg_host("http://192.168.5.1:8080/x?y", h, sizeof(h));
    CHECK_STR(h, "192.168.5.1");
    wg_host("http://example.org", h, sizeof(h));
    CHECK_STR(h, "example.org");
    char t[4];
    wg_host("http://abcdefgh/", t, sizeof(t));
    CHECK_STR(t, "abc");
}

int main(void)
{
    test_host_of_a_url();
    test_flags();
    test_default_name();
    test_run();
    test_exit_mapping();
    test_the_longest_connect_line_fits_its_buffer();
    return t_report("test_wget");
}
