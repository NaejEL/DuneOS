#include <unistd.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#include <duneos/bin_args.h>

#define USAGE "usage: dmesg"

extern int usleep(unsigned int usec);

/* A /dev/kmsg record is "pri,seq,ts_us,-;text\n" and, when the writer had a tag,
 * " TAG=<tag>\n". Print it as the ring's own "[L][tag] text" line, which the
 * `dbt shell klog` step parses. */
static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static size_t render(const char *rec, size_t n, char *out, size_t outsz)
{
    const char *semi = memchr(rec, ';', n);
    if (!semi) return 0;
    char level = 'I';
    switch (strtoul(rec, NULL, 10)) {
    case 3: level = 'E'; break;
    case 4: level = 'W'; break;
    case 7: level = 'D'; break;
    default: break;
    }

    const char *text = semi + 1;
    const char *end  = memchr(text, '\n', (size_t)(rec + n - text));
    if (!end) end = rec + n;
    const char *tag = NULL;
    size_t tag_len = 0;
    const char *dict = end < rec + n ? end + 1 : NULL;
    if (dict && (size_t)(rec + n - dict) > 5 && memcmp(dict, " TAG=", 5) == 0) {
        tag = dict + 5;
        const char *tend = memchr(tag, '\n', (size_t)(rec + n - tag));
        tag_len = (size_t)((tend ? tend : rec + n) - tag);
    }

    size_t o = 0;
    if (tag) {
        int h = snprintf(out, outsz, "[%c][%.*s] ", level, (int)tag_len, tag);
        if (h < 0 || (size_t)h >= outsz) return 0;
        o = (size_t)h;
    }
    for (const char *p = text; p < end && o + 3 < outsz; p++) {
        if (p[0] == '\\' && p + 3 < end && p[1] == 'x' &&
            hexval(p[2]) >= 0 && hexval(p[3]) >= 0) {
            out[o++] = (char)(hexval(p[2]) * 16 + hexval(p[3]));
            p += 3;
        } else {
            out[o++] = *p;
        }
    }
    return o;
}

void app_main(void)
{
    char ab[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4]; char *cwd;
    int argc = duneos_bin_args(ab, sizeof(ab), &cwd, argv, 4);
    duneos_opts_t o;
    if (duneos_bin_getopts(argc, argv, "", &o) != 0) { duneos_bin_badopt("dmesg", o.bad, USAGE); duneos_exit(1); }
    if (o.argi < argc) { duneos_bin_err("dmesg", USAGE); duneos_exit(1); }

    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        char msg[64];
        snprintf(msg, sizeof(msg), "cannot open /dev/kmsg (errno=%d)", errno);
        duneos_bin_err("dmesg", msg);
        duneos_exit(1);
    }

    /* One whole line per write, then ~2 ms so the USB-CDC FIFO drains. Bursting
     * the 16 KiB ring overruns TinyUSB's TX and silently drops the tail, which
     * hid the boot's app-launch logs. */
    /* The kernel refuses a read smaller than the record and does not consume it. Worst
     * record: 36 B header + 185 B of control bytes escaped x4 + "\n" + " TAG=x\n" = 784 B.
     * Rendered back, a line is at most the kernel's 192 B plus CRLF. */
    static char rec[784];
    static char line[192 + 8];
    ssize_t n;
    while ((n = read(fd, rec, sizeof(rec))) > 0) {
        size_t len = render(rec, (size_t)n, line, sizeof(line) - 2);
        line[len++] = '\r';
        line[len++] = '\n';
        write(STDOUT_FILENO, line, len);
        usleep(2000);
    }
    close(fd);
}
