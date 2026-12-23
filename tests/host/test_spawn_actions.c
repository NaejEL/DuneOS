/*
 * POSIX-05: the standard-stream plan a set of file actions makes, the posix_spawnp
 * search and the refusals before a spawn, from the shipped spawn_core.c.
 */
#include <errno.h>
#include <fcntl.h>

#include <stdint.h>
#include "duneos/abi.h"
#include "duneos/spawn_core.h"
#include "tassert.h"

static bool holds_3_and_5(int fd, void *ctx)
{
    (void)ctx;
    return fd == 3 || fd == 5;
}

static duneos_spawn_action_t open_a(int fd, const char *path, int oflag)
{
    return (duneos_spawn_action_t){ .kind = DUNEOS_SPAWN_ACT_OPEN, .fd = fd, .path = path,
                                    .oflag = oflag, .mode = 0644 };
}

static duneos_spawn_action_t dup_a(int src, int fd)
{
    return (duneos_spawn_action_t){ .kind = DUNEOS_SPAWN_ACT_DUP2, .fd = fd, .src = src };
}

static duneos_spawn_action_t close_a(int fd)
{
    return (duneos_spawn_action_t){ .kind = DUNEOS_SPAWN_ACT_CLOSE, .fd = fd };
}

static void test_targets_are_0_to_2(void)
{
    for (int fd = 0; fd < 3; fd++) {
        duneos_spawn_action_t o = open_a(fd, "/tmp/f", O_RDONLY), d = dup_a(3, fd), c = close_a(fd);
        CHECK_INT(duneos_spawn_action_check(&o), 0);
        CHECK_INT(duneos_spawn_action_check(&d), 0);
        CHECK_INT(duneos_spawn_action_check(&c), 0);
    }
    for (int fd = 3; fd <= 5; fd++) {
        duneos_spawn_action_t o = open_a(fd, "/tmp/f", O_RDONLY), d = dup_a(1, fd), c = close_a(fd);
        CHECK_INT(duneos_spawn_action_check(&o), -EBADF);
        CHECK_INT(duneos_spawn_action_check(&d), -EBADF);
        CHECK_INT(duneos_spawn_action_check(&c), -EBADF);
    }
    duneos_spawn_action_t neg = close_a(-1);
    CHECK_INT(duneos_spawn_action_check(&neg), -EBADF);
    duneos_spawn_action_t nopath = open_a(1, NULL, O_WRONLY);
    CHECK_INT(duneos_spawn_action_check(&nopath), -EINVAL);
    duneos_spawn_action_t bad = { .kind = 99, .fd = 1 };
    CHECK_INT(duneos_spawn_action_check(&bad), -EINVAL);
    char longp[DUNEOS_SPAWN_PATH_MAX + 4];
    memset(longp, 'x', sizeof(longp));
    longp[sizeof(longp) - 1] = '\0';
    duneos_spawn_action_t lg = open_a(1, longp, O_WRONLY);
    CHECK_INT(duneos_spawn_action_check(&lg), -ENAMETOOLONG);
}

static void test_default_plan(void)
{
    duneos_stdio_plan_t p;
    CHECK_INT(duneos_stdio_plan_build(&p, NULL, 0, holds_3_and_5, NULL), 0);
    CHECK(duneos_stdio_plan_is_default(&p));
    for (int fd = 0; fd < 3; fd++) CHECK_INT(p.map[fd], DUNEOS_STDIO_DEFAULT);
}

/* addopen(1, f) then adddup2(1, 2): both streams to f, one file, one offset. */
static void test_actions_apply_in_order(void)
{
    duneos_spawn_action_t acts[] = { open_a(1, "/tmp/f", O_WRONLY | O_CREAT), dup_a(1, 2) };
    duneos_stdio_plan_t p;
    CHECK_INT(duneos_stdio_plan_build(&p, acts, 2, holds_3_and_5, NULL), 0);
    CHECK(!duneos_stdio_plan_is_default(&p));
    CHECK(p.map[1] >= 0);
    CHECK_INT(p.map[2], p.map[1]);
    CHECK_INT(p.map[0], DUNEOS_STDIO_DEFAULT);
    CHECK_STR(p.file[p.map[1]].path, "/tmp/f");
    CHECK_INT(p.file[p.map[1]].kind, DUNEOS_SPAWN_ACT_OPEN);

    /* the other order is not the same plan: fd 2 copies what fd 1 was */
    duneos_spawn_action_t rev[] = { dup_a(1, 2), open_a(1, "/tmp/f", O_WRONLY | O_CREAT) };
    CHECK_INT(duneos_stdio_plan_build(&p, rev, 2, holds_3_and_5, NULL), 0);
    CHECK_INT(p.map[2], DUNEOS_STDIO_STDOUT);
    CHECK(p.map[1] >= 0);

    /* a later open of fd 1 leaves fd 2 on the earlier file */
    duneos_spawn_action_t re[] = { open_a(1, "/tmp/a", O_WRONLY), dup_a(1, 2),
                                   open_a(1, "/tmp/b", O_WRONLY) };
    CHECK_INT(duneos_stdio_plan_build(&p, re, 3, holds_3_and_5, NULL), 0);
    CHECK(p.map[1] != p.map[2]);
    CHECK_STR(p.file[p.map[1]].path, "/tmp/b");
    CHECK_STR(p.file[p.map[2]].path, "/tmp/a");
}

static void test_close_and_stdin(void)
{
    duneos_spawn_action_t acts[] = { close_a(0), close_a(2), open_a(1, "/tmp/f", O_WRONLY) };
    duneos_stdio_plan_t p;
    CHECK_INT(duneos_stdio_plan_build(&p, acts, 3, holds_3_and_5, NULL), 0);
    CHECK_INT(p.map[0], DUNEOS_STDIO_CLOSED);
    CHECK_INT(p.map[2], DUNEOS_STDIO_CLOSED);
    CHECK(p.map[1] >= 0);

    duneos_spawn_action_t in[] = { open_a(0, "/tmp/in", O_RDONLY) };
    CHECK_INT(duneos_stdio_plan_build(&p, in, 1, holds_3_and_5, NULL), 0);
    CHECK(p.map[0] >= 0);
    CHECK_INT(p.file[p.map[0]].oflag, O_RDONLY);
}

static void test_dup_of_a_held_fd(void)
{
    duneos_spawn_action_t ok[] = { dup_a(3, 1) };
    duneos_stdio_plan_t p;
    CHECK_INT(duneos_stdio_plan_build(&p, ok, 1, holds_3_and_5, NULL), 0);
    CHECK(p.map[1] >= 0);
    CHECK_INT(p.file[p.map[1]].kind, DUNEOS_SPAWN_ACT_DUP2);
    CHECK_INT(p.file[p.map[1]].src, 3);

    duneos_spawn_action_t no[] = { dup_a(4, 1) };
    CHECK_INT(duneos_stdio_plan_build(&p, no, 1, holds_3_and_5, NULL), -EBADF);
    CHECK_INT(duneos_stdio_plan_build(&p, no, 1, NULL, NULL), -EBADF);

    /* dup2(fd, fd) is a no-op and holds nothing */
    duneos_spawn_action_t same[] = { dup_a(1, 1) };
    CHECK_INT(duneos_stdio_plan_build(&p, same, 1, NULL, NULL), 0);
    CHECK(duneos_stdio_plan_is_default(&p));
}

/* The child's manifest decides an open, as it would for the child's own. */
static void test_open_judged_by_the_child(void)
{
    duneos_spawn_action_t w[] = { open_a(1, "/tmp/f", O_WRONLY | O_CREAT) };
    duneos_stdio_plan_t p;
    CHECK_INT(duneos_stdio_plan_build(&p, w, 1, NULL, NULL), 0);
    CHECK_INT(duneos_stdio_plan_check(&p, 0), -EACCES);
    CHECK_INT(duneos_stdio_plan_check(&p, DUNEOS_PERM_FS_READ), -EACCES);
    CHECK_INT(duneos_stdio_plan_check(&p, DUNEOS_PERM_FS_WRITE), 0);

    duneos_spawn_action_t r[] = { open_a(0, "/tmp/f", O_RDONLY) };
    CHECK_INT(duneos_stdio_plan_build(&p, r, 1, NULL, NULL), 0);
    CHECK_INT(duneos_stdio_plan_check(&p, DUNEOS_PERM_FS_WRITE), -EACCES);
    CHECK_INT(duneos_stdio_plan_check(&p, DUNEOS_PERM_FS_READ), 0);

    /* a device node by its own bit; an unlisted node is refused to every app */
    duneos_spawn_action_t d[] = { open_a(1, "/dev/null", O_WRONLY) };
    CHECK_INT(duneos_stdio_plan_build(&p, d, 1, NULL, NULL), 0);
    CHECK_INT(duneos_stdio_plan_check(&p, 0), 0);
    duneos_spawn_action_t u[] = { open_a(1, "/dev/nosuchnode", O_WRONLY) };
    CHECK_INT(duneos_stdio_plan_build(&p, u, 1, NULL, NULL), 0);
    CHECK_INT(duneos_stdio_plan_check(&p, UINT32_MAX >> 1), -EACCES);

    /* a dup of a fd the parent holds, and a close, need nothing */
    duneos_spawn_action_t k[] = { dup_a(3, 1), close_a(2) };
    CHECK_INT(duneos_stdio_plan_build(&p, k, 2, holds_3_and_5, NULL), 0);
    CHECK_INT(duneos_stdio_plan_check(&p, 0), 0);
}

static bool only_sd_bin_ls(const char *path, void *ctx)
{
    (void)ctx;
    return strcmp(path, "/sd/bin/ls.dap") == 0;
}

static bool only_apps_game(const char *path, void *ctx)
{
    (void)ctx;
    return strcmp(path, "/sd/apps/game.dap") == 0;
}

static bool none(const char *path, void *ctx)
{
    (void)path; (void)ctx;
    return false;
}

static bool both_bins(const char *path, void *ctx)
{
    (void)ctx;
    return strcmp(path, "/bin/ls.dap") == 0 || strcmp(path, "/sd/bin/ls.dap") == 0;
}

static void test_spawnp_search(void)
{
    char out[64];
    CHECK_INT(duneos_spawn_resolve("ls", true, NULL, only_sd_bin_ls, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/bin/ls.dap");
    CHECK_INT(duneos_spawn_resolve("game", true, NULL, only_apps_game, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/apps/game.dap");
    /* flash first, then SD bin, then SD apps */
    CHECK_INT(duneos_spawn_resolve("ls", true, NULL, both_bins, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/bin/ls.dap");
    CHECK_INT(duneos_spawn_resolve("ls", true, NULL, none, NULL, out, sizeof(out)), -ENOENT);

    /* a suffix the loader knows is not doubled */
    CHECK_INT(duneos_spawn_resolve("ls.dap", true, NULL, only_sd_bin_ls, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/bin/ls.dap");

    /* a name with a slash is the path, never searched, existence left to the loader */
    CHECK_INT(duneos_spawn_resolve("/bin/ls.dap", true, NULL, none, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/bin/ls.dap");
    CHECK_INT(duneos_spawn_resolve("rel/x.dap", true, NULL, none, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "rel/x.dap");
    /* posix_spawn (no search) takes a bare name as the path too */
    CHECK_INT(duneos_spawn_resolve("ls", false, NULL, only_sd_bin_ls, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "ls");

    CHECK_INT(duneos_spawn_resolve("", true, NULL, none, NULL, out, sizeof(out)), -EINVAL);
    char tiny[8];
    CHECK_INT(duneos_spawn_resolve("longername", true, NULL, only_sd_bin_ls, NULL, tiny, sizeof(tiny)),
              -ENAMETOOLONG);
}

/* SHELL-RUN-01: posix_spawnp follows the caller's PATH, else the default order. */
static void test_spawnp_path(void)
{
    char out[64];
    char *const env_apps[] = { "HOME=/", "PATH=/sd/apps:/bin", NULL };
    char *const env_none[] = { "HOME=/", NULL };

    CHECK_STR(duneos_spawn_path_of(env_apps), "/sd/apps:/bin");
    CHECK(duneos_spawn_path_of(env_none) == NULL);
    CHECK_STR(duneos_spawn_path_entry("PATH=/x"), "/x");
    CHECK(duneos_spawn_path_entry("PATHX=/x") == NULL);

    /* the caller's order wins over the default one */
    CHECK_INT(duneos_spawn_resolve("ls", true, duneos_spawn_path_of(env_apps), both_bins, NULL,
                                   out, sizeof(out)), 0);
    CHECK_STR(out, "/bin/ls.dap");
    CHECK_INT(duneos_spawn_resolve("game", true, duneos_spawn_path_of(env_apps), only_apps_game,
                                   NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/apps/game.dap");

    /* a PATH that leaves /sd/apps out does not reach it */
    CHECK_INT(duneos_spawn_resolve("game", true, "/bin:/sd/bin", only_apps_game, NULL, out,
                                   sizeof(out)), -ENOENT);

    /* no PATH in the environment, or an empty one: the default order */
    CHECK_INT(duneos_spawn_resolve("game", true, duneos_spawn_path_of(env_none), only_apps_game,
                                   NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/sd/apps/game.dap");
    CHECK_INT(duneos_spawn_resolve("ls", true, "", both_bins, NULL, out, sizeof(out)), 0);
    CHECK_STR(out, "/bin/ls.dap");

    CHECK_INT(duneos_spawn_resolve("nosuch", true, "/bin:/sd/apps", none, NULL, out, sizeof(out)),
              -ENOENT);
}

static void test_admission(void)
{
    CHECK_INT(duneos_spawn_admit(true, false, 0), 0);
    CHECK_INT(duneos_spawn_admit(false, false, 0), EPERM);   /* a thread of an app */
    CHECK_INT(duneos_spawn_admit(true, true, 0), EPERM);     /* a captured run */
    CHECK_INT(duneos_spawn_admit(true, false, 0x02), EINVAL);
    CHECK_INT(duneos_spawn_admit(false, true, 1), EPERM);

    CHECK_INT(duneos_spawn_errno(0), 0);
    CHECK_INT(duneos_spawn_errno(-EBUSY), -EAGAIN);    /* six children already */
    CHECK_INT(duneos_spawn_errno(-EMFILE), -EAGAIN);   /* the table is full */
    CHECK_INT(duneos_spawn_errno(-ENOENT), -ENOENT);
    CHECK_INT(duneos_spawn_errno(-ENOMEM), -ENOMEM);
}

int main(void)
{
    test_targets_are_0_to_2();
    test_default_plan();
    test_actions_apply_in_order();
    test_close_and_stdin();
    test_dup_of_a_held_fd();
    test_open_judged_by_the_child();
    test_spawnp_search();
    test_spawnp_path();
    test_admission();
    return t_report("test_spawn_actions");
}
