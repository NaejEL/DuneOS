/*
 * test_shell_run_path.c — TMPFS-03, SHELL-RUN-01: a command word is searched in $PATH
 * (default /bin:/sd/bin:/sd/apps), for apps and scripts alike.
 */
#include "shell_run_path.h"
#include "tassert.h"

static const char *g_files[8];

static int fake_exists(void *ctx, const char *path)
{
    (void)ctx;
    for (int i = 0; g_files[i]; i++)
        if (strcmp(g_files[i], path) == 0) return 1;
    return 0;
}

static const char *g_path = SHELL_DEFAULT_PATH;

static int resolve(const char *arg, char *out, size_t cap)
{
    return shell_run_resolve(arg, g_path, out, cap, fake_exists, NULL);
}

static void test_flash_bin_only(void)
{
    char out[64];
    g_files[0] = "/bin/test_crash.dap";
    g_files[1] = NULL;
    CHECK_INT(resolve("test_crash", out, sizeof out), 1);
    CHECK_STR(out, "/bin/test_crash.dap");
}

static void test_search_order(void)
{
    char out[64];
    g_files[0] = "/sd/apps/x.dap";
    g_files[1] = "/sd/bin/x.dap";
    g_files[2] = NULL;
    CHECK_INT(resolve("x", out, sizeof out), 1);
    CHECK_STR(out, "/sd/bin/x.dap");

    g_files[2] = "/bin/x.dap";
    g_files[3] = NULL;
    CHECK_INT(resolve("x", out, sizeof out), 1);
    CHECK_STR(out, "/bin/x.dap");

    g_files[0] = "/sd/apps/y.dap";
    g_files[1] = NULL;
    CHECK_INT(resolve("y", out, sizeof out), 1);
    CHECK_STR(out, "/sd/apps/y.dap");
}

static void test_extension_is_not_doubled(void)
{
    char out[64];
    g_files[0] = "/bin/a.dap";
    g_files[1] = NULL;
    CHECK_INT(resolve("a.dap", out, sizeof out), 1);
    CHECK_STR(out, "/bin/a.dap");
}

static void test_not_found_returns_name_for_cwd(void)
{
    char out[64];
    g_files[0] = NULL;
    CHECK_INT(resolve("nope", out, sizeof out), 0);
    CHECK_STR(out, "nope.dap");
}

static void test_slash_is_used_as_given(void)
{
    char out[64];
    g_files[0] = "/bin/t.dap";
    g_files[1] = NULL;
    CHECK_INT(resolve("/sd/apps/t", out, sizeof out), 0);
    CHECK_STR(out, "/sd/apps/t.dap");
    CHECK_INT(resolve("sub/t.dap", out, sizeof out), 0);
    CHECK_STR(out, "sub/t.dap");
}

static void test_too_long_is_refused(void)
{
    char out[8];
    g_files[0] = NULL;
    CHECK_INT(resolve("averylongname", out, sizeof out), -1);
    char big[200];
    memset(big, 'a', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    char out2[512];
    CHECK_INT(resolve(big, out2, sizeof out2), -1);
}

static void test_path_variable_decides(void)
{
    char out[64];
    g_files[0] = "/sd/apps/game.dap";
    g_files[1] = "/bin/game.dap";
    g_files[2] = NULL;
    g_path = "/sd/apps:/bin";
    CHECK_INT(resolve("game", out, sizeof out), 1);
    CHECK_STR(out, "/sd/apps/game.dap");
    g_path = "/bin";
    CHECK_INT(resolve("game", out, sizeof out), 1);
    CHECK_STR(out, "/bin/game.dap");
    g_files[1] = NULL;
    CHECK_INT(resolve("game", out, sizeof out), 0);   /* /sd/apps is not on this PATH */
    CHECK_STR(out, "game.dap");
    g_path = "";                                      /* empty: the default order */
    CHECK_INT(resolve("game", out, sizeof out), 1);
    CHECK_STR(out, "/sd/apps/game.dap");
    g_path = NULL;
    CHECK_INT(resolve("game", out, sizeof out), 1);
    g_path = "::/bin::";                              /* empty elements are skipped */
    CHECK_INT(resolve("game", out, sizeof out), 0);
    g_path = SHELL_DEFAULT_PATH;
}

static void test_dap_as_typed(void)
{
    char out[64];
    g_files[0] = "/sd/apps/snake.dap";
    g_files[1] = NULL;
    CHECK_INT(resolve("snake.dap", out, sizeof out), 1);
    CHECK_STR(out, "/sd/apps/snake.dap");
    char a[64], b[64];
    CHECK_INT(resolve("snake", a, sizeof a), 1);
    CHECK_INT(resolve("snake.dap", b, sizeof b), 1);
    CHECK_STR(a, b);
}

static void test_script_follows_path(void)
{
    char out[64];
    g_files[0] = "/sd/apps/s.sh";
    g_files[1] = NULL;
    CHECK_INT(shell_script_resolve("s.sh", g_path, out, sizeof out, fake_exists, NULL),
              SHELL_SCRIPT_FOUND);
    CHECK_STR(out, "/sd/apps/s.sh");
    CHECK_INT(shell_script_resolve("s.sh", "/bin", out, sizeof out, fake_exists, NULL),
              SHELL_SCRIPT_MISSING);
    CHECK_INT(shell_script_resolve("./s.sh", g_path, out, sizeof out, fake_exists, NULL),
              SHELL_SCRIPT_PATH);
}

int main(void)
{
    test_path_variable_decides();
    test_dap_as_typed();
    test_script_follows_path();
    test_flash_bin_only();
    test_search_order();
    test_extension_is_not_doubled();
    test_not_found_returns_name_for_cwd();
    test_slash_is_used_as_given();
    test_too_long_is_refused();
    return t_report("test_shell_run_path");
}
