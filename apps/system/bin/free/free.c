/*
 * free — procps's table over /proc/meminfo. The per-region figures (largest block, code
 * RAM, DMA, the exec pool, the arena) are the DuneOS keys of that file: `cat /proc/meminfo`.
 */

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "free_fmt.h"

#define FREE_MAX_ARGS 6
#define MEMINFO_MAX   1024
#define FREE_LINE_MAX 200

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    char b[FREE_LINE_MAX];
    int n = snprintf(b, sizeof(b), "%s\n", line);
    /* snprintf returns the length it wanted, not the length it stored. */
    if (n > 0) write(is_error ? STDERR_FILENO : STDOUT_FILENO, b, n < (int)sizeof(b) ? (size_t)n : sizeof(b) - 1);
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[FREE_MAX_ARGS]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, FREE_MAX_ARGS);
    if (argc == 0) {
        duneos_bin_err("free", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    char text[MEMINFO_MAX];
    int fd = open("/proc/meminfo", O_RDONLY);
    if (fd < 0) {
        duneos_bin_err("free", "/proc/meminfo: cannot open");
        duneos_exit(1);
    }
    int n = (int)read(fd, text, sizeof(text) - 1);
    close(fd);
    text[n > 0 ? n : 0] = '\0';

    free_mem_t mem;
    if (free_parse_meminfo(text, &mem) != 0) {
        duneos_bin_err("free", "/proc/meminfo: no MemTotal");
        duneos_exit(1);
    }

    int rc = free_run(argc, argv, &mem, say, NULL);
    if (rc != FREE_EXIT_OK) duneos_exit(rc);
}
