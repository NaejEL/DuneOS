/*
 * evtest — print the events of an input device. Stop it with an interrupt (Ctrl-C),
 * which ends the blocking read.
 */

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "evtest_fmt.h"

extern int ioctl(int fd, unsigned long request, ...);

#define EVTEST_DEFAULT_DEVICE "/dev/input/event0"

static void line(const char *s, size_t n)
{
    write(STDOUT_FILENO, s, n);
    write(STDOUT_FILENO, "\n", 1);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    if (argc == 0) {
        duneos_bin_err("evtest", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) {
        duneos_bin_badopt("evtest", o.bad, EVTEST_USAGE);
        duneos_exit(1);
    }
    if (argc - o.argi > 1) { duneos_bin_err("evtest", EVTEST_USAGE); duneos_exit(1); }

    char path[128];
    if (o.argi < argc) duneos_bin_resolve(argv[o.argi], cwd, path, sizeof(path));
    else snprintf(path, sizeof(path), "%s", EVTEST_DEFAULT_DEVICE);

    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        char m[160];
        snprintf(m, sizeof(m), "%s: %s", path, strerror(errno));
        duneos_bin_err("evtest", m);
        duneos_exit(1);
    }

    input_topology_t topo;
    memset(&topo, 0, sizeof(topo));
    ioctl(fd, INPUT_GET_TOPOLOGY, &topo);

    char text[128];
    for (unsigned i = 0; i < EVTEST_HEADER_LINES; i++) {
        int n = evtest_fmt_header(i, path, &topo, text, sizeof(text));
        if (n > 0) line(text, (size_t)n);
    }

    input_event_t ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        int n = evtest_fmt_event(&ev, text, sizeof(text));
        if (n > 0) line(text, (size_t)n);
    }
    close(fd);
}
