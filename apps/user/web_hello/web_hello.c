/*
 * web_hello — serves one page whatever the link: GET / answers "DuneOS web OK".
 *
 *   web_hello [-p [<addr>|<ifname>:]<port>]
 *
 * It starts no network and names no interface of its own: the default is every address,
 * port 80, and -p narrows it as BusyBox httpd's does. A port already in use is reported
 * and ends the run, as on Linux.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include "duneos/errname.h"
#include "duneos/httpd.h"
#include "duneos/libdune.h"

extern int usleep(unsigned int usec);

#define DEFAULT_PORT 80
#define POLL_MS      500
#define MAX_ARGS     6
#define USAGE        "usage: web_hello [-p [<addr>|<ifname>:]<port>]"

static const char PAGE[] = "<html><body><h1>DuneOS web OK</h1></body></html>\n";

static httpd_t s_srv;

static void say(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void say(int fd, const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) write(fd, buf, (size_t)(n < (int)sizeof(buf) ? n : (int)sizeof(buf) - 1));
}

static void on_root(const httpd_request_t *req, httpd_response_t *resp, void *ctx)
{
    (void)req; (void)ctx;
    resp->status       = 200;
    resp->content_type = "text/html";
    resp->body         = PAGE;
    resp->body_len     = sizeof(PAGE) - 1;
}

void app_main(void)
{
    char abuf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[MAX_ARGS];
    char *cwd;
    int argc = duneos_bin_args(abuf, sizeof(abuf), &cwd, argv, MAX_ARGS);

    char listen[HTTPD_IFNAME_MAX + 16];
    listen[0] = '\0';
    uint16_t port = DEFAULT_PORT;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-p") == 0 && i + 1 < argc &&
            httpd_parse_port_arg(argv[i + 1], listen, sizeof(listen), &port) == 0) {
            i++;
        } else {
            if (argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "-p") != 0)
                duneos_bin_badopt("web_hello", argv[i][1], USAGE);
            else say(STDERR_FILENO, "%s\r\n", USAGE);
            duneos_exit(1);
        }
    }

    httpd_init(&s_srv);
    httpd_route(&s_srv, "/", on_root, NULL);
    int rc = httpd_listen_on(&s_srv, listen[0] ? listen : NULL, port);
    if (rc < 0) {
        const bool bind_failed = rc == -EADDRINUSE || rc == -EADDRNOTAVAIL || rc == -EACCES;
        say(STDERR_FILENO, "web_hello: %s%s\r\n", bind_failed ? "bind: " : "", net_errtext(rc));
        duneos_exit(1);
    }
    say(STDOUT_FILENO, "web_hello: serving on port %u%s\r\n", (unsigned)port, httpd_pending(&s_srv) ? " (waiting for an address)" : "");

    for (;;) {
        rc = httpd_poll(&s_srv, POLL_MS);
        if (rc == -EINTR) break;
        if (rc < 0) usleep(POLL_MS * 1000);
    }
    httpd_close(&s_srv);
    duneos_exit(0);
}
