#include <dirent.h>

#include "tassert.h"
#include "ls_fmt.h"

static void fmt(const char *flags, const char *name, int dir, int exec, uint64_t size,
                int64_t mtime, char *out)
{
    char *argv[] = { "ls", (char *)flags };
    ls_opts_t o;
    int first;
    ls_parse(flags ? 2 : 1, argv, &o, &first);
    ls_format(&o, name, dir, exec, size, mtime, out, 128);
}

int main(void)
{
    char out[128];

    fmt(NULL, "bin", 1, 0, 0, 0, out);
    CHECK_STR(out, "bin");
    fmt("-1", "a.txt", 0, 0, 3, 0, out);
    CHECK_STR(out, "a.txt");
    fmt("-p", "bin", 1, 0, 0, 0, out);
    CHECK_STR(out, "bin/");
    fmt("-p", "run", 0, 1, 0, 0, out);
    CHECK_STR(out, "run");
    fmt("-F", "run", 0, 1, 0, 0, out);
    CHECK_STR(out, "run*");
    fmt("-F", "bin", 1, 0, 0, 0, out);
    CHECK_STR(out, "bin/");

    /* 2026-12-23 10:05:09 UTC */
    fmt("-l", "notes.txt", 0, 0, 1234, 1798020309, out);
    CHECK_STR(out, "-rw-r--r--  1 root     root         1234 Dec 23 10:05 notes.txt");
    fmt("-l", "sd", 1, 0, 0, 0, out);
    CHECK_STR(out, "drwxr-xr-x  1 root     root            0 Jan  1 00:00 sd");
    fmt("-lh", "big", 0, 0, 5 * 1024 * 1024, 0, out);
    CHECK_STR(out, "-rw-r--r--  1 root     root         5.0M Jan  1 00:00 big");

    ls_opts_t o;
    int first = 0;
    char *argv[] = { "ls", "-la", "/bin" };
    CHECK_INT(ls_parse(3, argv, &o, &first), 0);
    CHECK(o.lng && o.all && !o.human);
    CHECK_INT(first, 2);
    char *bad[] = { "ls", "-x" };
    CHECK_INT(ls_parse(2, bad, &o, &first), 'x');

    static const char *const none_needed[] = { NULL, "-a", "-1", "-p" };
    for (unsigned i = 0; i < sizeof none_needed / sizeof none_needed[0]; i++) {
        char *av[] = { "ls", (char *)none_needed[i] };
        ls_parse(none_needed[i] ? 2 : 1, av, &o, &first);
        CHECK_INT(ls_needs_stat(&o, DT_REG), 0);
        CHECK_INT(ls_needs_stat(&o, DT_DIR), 0);
        CHECK_INT(ls_needs_stat(&o, DT_UNKNOWN), 1);
        CHECK_INT(ls_needs_stat(&o, DT_LNK), 1);
    }
    char *lng[] = { "ls", "-l" };
    ls_parse(2, lng, &o, &first);
    CHECK_INT(ls_needs_stat(&o, DT_REG), 1);
    CHECK_INT(ls_needs_stat(&o, DT_DIR), 1);
    CHECK_INT(ls_needs_stat(&o, DT_UNKNOWN), 1);
    char *cls[] = { "ls", "-F" };
    ls_parse(2, cls, &o, &first);
    CHECK_INT(ls_needs_stat(&o, DT_REG), 1);
    CHECK_INT(ls_needs_stat(&o, DT_DIR), 0);
    CHECK_INT(ls_needs_stat(&o, DT_UNKNOWN), 1);

    return t_report("test_ls_fmt");
}
