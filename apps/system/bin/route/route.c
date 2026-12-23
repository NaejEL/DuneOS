/*
 * route — the kernel's IPv4 routing table, read from /proc/net/route as net-tools prints it.
 * Read-only and always numeric: there is no `route add` or name resolution.
 */

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "route_fmt.h"

#define ROUTE_FILE_MAX 640

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    if (argc == 0) {
        duneos_bin_err("route", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "n", &o) != 0) {
        duneos_bin_badopt("route", o.bad, ROUTE_USAGE);
        duneos_exit(1);
    }
    if (o.argi < argc) { duneos_bin_err("route", ROUTE_USAGE); duneos_exit(1); }

    char text[ROUTE_FILE_MAX];
    int fd = open("/proc/net/route", O_RDONLY);
    if (fd < 0) {
        duneos_bin_err("route", "/proc/net/route: no routing table");
        duneos_exit(1);
    }
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    text[n > 0 ? n : 0] = '\0';

    char out[768];
    size_t len = route_format_table(text, out, sizeof(out));
    write(STDOUT_FILENO, out, len);
}
