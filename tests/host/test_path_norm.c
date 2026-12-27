/* Paths with `.`, `..` and repeated slashes, from the header the shell and the commands use, and
 * the operands the remover refuses. Text only: nothing here opens or removes a file. */
#include "duneos/path_norm.h"
#include "../../apps/system/bin/rm/rm_refuse.h"
#include "tassert.h"

int main(void)
{
    static const char *const c[][2] = {
        { "/", "/" }, { "//", "/" }, { "/.", "/" }, { "/..", "/" }, { "/../..", "/" }, { "/a", "/a" },
        { "/a/", "/a" }, { "/a//b", "/a/b" }, { "/bin/../data", "/data" }, { "/bin/..", "/" },
        { "/a/b/../../c", "/c" }, { "/a/../../../c/./d/", "/c/d" }, { "/.a/..b/...", "/.a/..b/..." },
        { "/sd/apps/../../dev/fb0", "/dev/fb0" }, { "rel/../x", "rel/../x" }, { "", "" },
    };
    for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
        char p[64];
        snprintf(p, sizeof(p), "%s", c[i][0]);
        duneos_path_normalize(p);
        CHECK_STR(p, c[i][1]);
    }

    static const struct { const char *arg, *path; int refuse; } o[] = {
        { "/", "/", 1 }, { "//", "/", 1 }, { ".", "/sd", 1 }, { "..", "/", 1 }, { "d/..", "/sd", 1 },
        { "d/../", "/sd", 1 }, { "d/.", "/sd/d", 1 }, { "a/../..", "/", 1 }, { "../bin/..", "/", 1 },
        { "d", "/sd/d", 0 }, { "d/", "/sd/d", 0 }, { "../x", "/x", 0 }, { ".a", "/sd/.a", 0 },
        { "..a", "/sd/..a", 0 }, { "a.", "/sd/a.", 0 }, { "d/...", "/sd/d/...", 0 }, { "", "/sd", 0 },
    };
    for (unsigned i = 0; i < sizeof(o) / sizeof(o[0]); i++)
        CHECK_INT(rm_refuses(o[i].arg, o[i].path), o[i].refuse);
    return t_report("test_path_norm");
}
