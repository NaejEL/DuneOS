/*
 * sha256sum — the SHA-256 of each FILE, as `HASH  NAME` lines like coreutils and BusyBox.
 * An unreadable file is reported and the rest are still hashed; the status is then 1.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>
#include <duneos/sha256.h>

#define USAGE "usage: sha256sum FILE..."

static int hash_file(const char *path, char *hex)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -errno;

    sha256_ctx_t c;
    uint8_t buf[512], digest[SHA256_DIGEST_LEN];
    int rc = 0;
    sha256_init(&c);
    for (;;) {
        int n = (int)read(fd, buf, sizeof(buf));
        if (n < 0) { rc = -errno; break; }
        if (n == 0) break;
        sha256_update(&c, buf, (size_t)n);
    }
    close(fd);
    if (rc) return rc;
    sha256_final(&c, digest);
    sha256_hex(digest, hex);
    return 0;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[16]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 16);
    if (argc == 0) {
        duneos_bin_err("sha256sum", "no arguments received \xe2\x80\x94 command not run");
        duneos_exit(1);
    }

    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) {
        duneos_bin_badopt("sha256sum", o.bad, USAGE);
        duneos_exit(1);
    }
    if (argc - o.argi < 1) { duneos_bin_err("sha256sum", USAGE); duneos_exit(1); }

    int failed = 0;
    for (int i = o.argi; i < argc; i++) {
        char path[256], hex[SHA256_HEX_LEN], line[SHA256_HEX_LEN + 270];
        duneos_bin_resolve(argv[i], cwd, path, sizeof(path));
        int rc = hash_file(path, hex);
        if (rc) {
            char m[300];
            snprintf(m, sizeof(m), "%s: %s", argv[i], strerror(-rc));
            duneos_bin_err("sha256sum", m);
            failed = 1;
            continue;
        }
        int n = snprintf(line, sizeof(line), "%s  %s\n", hex, argv[i]);
        if (n > 0) write(STDOUT_FILENO, line, (size_t)(n < (int)sizeof(line) ? n : (int)sizeof(line) - 1));
    }
    if (failed) duneos_exit(1);
}
