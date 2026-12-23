#include "tassert.h"
#include "du_walk.h"

#include <string.h>

static char out[2048], err[512];

static void say(const char *line, int is_error, void *ctx)
{
    (void)ctx;
    char *dst = is_error ? err : out;
    strcat(dst, line);
    strcat(dst, "\n");
}

/* /a/b/f1 (1500 B), /a/c/f2 (10 B), /a/f3 (2048 B) */
static int fstat_(void *ctx, const char *path, int *is_dir, uint64_t *size)
{
    (void)ctx;
    *is_dir = 0;
    *size = 0;
    if (!strcmp(path, "/a") || !strcmp(path, "/a/b") || !strcmp(path, "/a/c")) { *is_dir = 1; return 0; }
    if (!strcmp(path, "/a/b/f1")) { *size = 1500; return 0; }
    if (!strcmp(path, "/a/c/f2")) { *size = 10; return 0; }
    if (!strcmp(path, "/a/f3")) { *size = 2048; return 0; }
    return -2;
}

static int scan(void *ctx, const char *path, char *scratch, du_visit_fn visit, void *vctx)
{
    (void)ctx;
    (void)scratch;
    if (!strcmp(path, "/a")) {
        visit(vctx, "b", 1, 0);
        visit(vctx, "c", 1, 0);
        visit(vctx, "f3", 0, 2048);
    } else if (!strcmp(path, "/a/b")) {
        visit(vctx, "f1", 0, 1500);
    } else if (!strcmp(path, "/a/c")) {
        visit(vctx, "f2", 0, 10);
    } else {
        return -2;
    }
    return 0;
}

static int run(int argc, char **argv)
{
    du_env_t env = { "/", fstat_, scan, say, NULL };
    out[0] = err[0] = '\0';
    return du_run(&env, argc, argv);
}

int main(void)
{
    char *tree[] = { "du", "a" };
    CHECK_INT(run(2, tree), 0);
    CHECK_STR(out, "2\ta/b\n1\ta/c\n5\ta\n");

    char *sum[] = { "du", "-s", "a" };
    CHECK_INT(run(3, sum), 0);
    CHECK_STR(out, "5\ta\n");

    char *human[] = { "du", "-sh", "/a/f3" };
    CHECK_INT(run(3, human), 0);
    CHECK_STR(out, "2.0K\t/a/f3\n");

    char *miss[] = { "du", "nosuch" };
    CHECK_INT(run(2, miss), 1);
    CHECK_STR(err, "du: nosuch: No such file or directory\n");

    char *bad[] = { "du", "-x" };
    CHECK_INT(run(2, bad), 1);
    CHECK(strstr(err, "usage: du") != NULL);

    return t_report("test_du_walk");
}
