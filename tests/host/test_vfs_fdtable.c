/*
 * test_vfs_fdtable.c — the native VFS fd table, from the shipped source:
 * lowest-free allocation, the 64-fd bound, EBADF, F_DUPFD and dup2 with the
 * backend seeing one close per open file.
 */
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>

#include "duneos/osal.h"
#include "duneos/vfs_fdtable.h"
#include "tassert.h"

static int closes[DUNEOS_VFS_FD_MAX + 4];
static atomic_int close_calls;
static atomic_int closes_of_500;
static int close_result;

static int fake_close(void *ctx, int handle)
{
    (void)ctx;
    if (handle >= 0 && handle < (int)(sizeof(closes) / sizeof(closes[0]))) closes[handle]++;
    atomic_fetch_add(&close_calls, 1);
    if (handle == 500) atomic_fetch_add(&closes_of_500, 1);
    return close_result;
}

static const duneos_vfs_backend_t be = { .name = "fake", .close = fake_close };
static const duneos_vfs_backend_t be_noclose = { .name = "noclose" };

static void reset(duneos_vfs_fdtable_t *t)
{
    duneos_vfs_fdtable_init(t);
    memset(closes, 0, sizeof(closes));
    atomic_store(&close_calls, 0);
    atomic_store(&closes_of_500, 0);
    close_result = 0;
}

static int open_handle(duneos_vfs_fdtable_t *t, int handle)
{
    duneos_vfs_target_t tg = { .backend = &be, .ctx = NULL, .handle = handle };
    return duneos_vfs_fd_alloc(t, &tg);
}

static void test_lowest_free_first(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    CHECK_INT(open_handle(&t, 10), 0);
    CHECK_INT(open_handle(&t, 11), 1);
    CHECK_INT(open_handle(&t, 12), 2);
    CHECK_INT(duneos_vfs_fd_close(&t, 1), 0);
    CHECK_INT(open_handle(&t, 13), 1);
    CHECK_INT(duneos_vfs_fd_close(&t, 0), 0);
    CHECK_INT(duneos_vfs_fd_close(&t, 2), 0);
    CHECK_INT(open_handle(&t, 14), 0);
    CHECK_INT(open_handle(&t, 15), 2);

    duneos_vfs_target_t tg;
    CHECK_INT(duneos_vfs_fd_get(&t, 1, &tg), 0);
    CHECK_INT(tg.handle, 13);
    CHECK(tg.backend == &be);
}

static void test_the_65th_open_is_emfile(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    for (int i = 0; i < DUNEOS_VFS_FD_MAX; i++) CHECK_INT(open_handle(&t, i), i);
    CHECK_INT(duneos_vfs_fd_count(&t), DUNEOS_VFS_FD_MAX);
    CHECK_INT(open_handle(&t, 99), -EMFILE);
    CHECK_INT(duneos_vfs_fd_dup(&t, 0, 0), -EMFILE);

    CHECK_INT(duneos_vfs_fd_close(&t, 37), 0);
    CHECK_INT(open_handle(&t, 99), 37);
}

static void test_ebadf(void)
{
    duneos_vfs_fdtable_t t;
    duneos_vfs_target_t tg;
    reset(&t);

    CHECK_INT(duneos_vfs_fd_close(&t, 5), -EBADF);
    CHECK_INT(duneos_vfs_fd_get(&t, 5, &tg), -EBADF);
    CHECK_INT(duneos_vfs_fd_close(&t, -1), -EBADF);
    CHECK_INT(duneos_vfs_fd_close(&t, DUNEOS_VFS_FD_MAX), -EBADF);
    CHECK_INT(duneos_vfs_fd_get(&t, DUNEOS_VFS_FD_MAX, &tg), -EBADF);

    int fd = open_handle(&t, 1);
    CHECK_INT(duneos_vfs_fd_close(&t, fd), 0);
    CHECK_INT(duneos_vfs_fd_close(&t, fd), -EBADF);
    CHECK_INT(duneos_vfs_fd_get(&t, fd, &tg), -EBADF);
    CHECK_INT(atomic_load(&close_calls), 1);

    CHECK_INT(duneos_vfs_fd_dup(&t, 7, 0), -EBADF);
    CHECK_INT(duneos_vfs_fd_dup2(&t, 7, 8), -EBADF);
    CHECK_INT(duneos_vfs_fd_dup2(&t, fd, DUNEOS_VFS_FD_MAX), -EBADF);

    duneos_vfs_target_t none = { 0 };
    CHECK_INT(duneos_vfs_fd_alloc(&t, &none), -EINVAL);
    CHECK_INT(duneos_vfs_fd_alloc(&t, NULL), -EINVAL);
}

static void test_dupfd_takes_the_lowest_free_from_min(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    int a = open_handle(&t, 20);
    CHECK_INT(open_handle(&t, 21), 1);
    CHECK_INT(open_handle(&t, 22), 2);

    CHECK_INT(duneos_vfs_fd_dup(&t, a, 0), 3);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, 10), 10);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, 10), 11);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, 2), 4);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, -1), -EINVAL);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, DUNEOS_VFS_FD_MAX), -EINVAL);

    while (duneos_vfs_fd_dup(&t, a, 0) >= 0) {
    }
    CHECK_INT(duneos_vfs_fd_count(&t), DUNEOS_VFS_FD_MAX);
    CHECK_INT(duneos_vfs_fd_dup(&t, a, 60), -EMFILE);

    CHECK_INT(atomic_load(&close_calls), 0);
}

static void test_dup2_closes_a_handle_once(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    int a = open_handle(&t, 30);
    CHECK_INT(duneos_vfs_fd_dup2(&t, a, 9), 9);

    CHECK_INT(duneos_vfs_fd_close(&t, a), 0);
    CHECK_INT(atomic_load(&close_calls), 0);
    duneos_vfs_target_t tg;
    CHECK_INT(duneos_vfs_fd_get(&t, 9, &tg), 0);
    CHECK_INT(tg.handle, 30);

    CHECK_INT(duneos_vfs_fd_close(&t, 9), 0);
    CHECK_INT(closes[30], 1);
    CHECK_INT(atomic_load(&close_calls), 1);
    CHECK_INT(duneos_vfs_fd_count(&t), 0);
}

static void test_dup2_onto_an_open_fd_closes_what_it_named(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    int a = open_handle(&t, 40);
    int b = open_handle(&t, 41);
    close_result = -EIO;
    CHECK_INT(duneos_vfs_fd_dup2(&t, a, b), b);
    CHECK_INT(closes[41], 1);
    CHECK_INT(closes[40], 0);

    close_result = 0;
    CHECK_INT(duneos_vfs_fd_dup2(&t, a, a), a);
    CHECK_INT(duneos_vfs_fd_dup2(&t, a, b), b);
    CHECK_INT(atomic_load(&close_calls), 1);

    CHECK_INT(duneos_vfs_fd_close(&t, a), 0);
    CHECK_INT(closes[40], 0);
    CHECK_INT(duneos_vfs_fd_close(&t, b), 0);
    CHECK_INT(closes[40], 1);
    CHECK_INT(atomic_load(&close_calls), 2);
}

static void test_dup_chain_closes_on_the_last_fd(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    int a = open_handle(&t, 50);
    int b = duneos_vfs_fd_dup(&t, a, 0);
    int c = duneos_vfs_fd_dup(&t, b, 20);

    CHECK_INT(duneos_vfs_fd_close(&t, b), 0);
    CHECK_INT(duneos_vfs_fd_close(&t, a), 0);
    CHECK_INT(atomic_load(&close_calls), 0);
    CHECK_INT(duneos_vfs_fd_close(&t, c), 0);
    CHECK_INT(closes[50], 1);
    CHECK_INT(atomic_load(&close_calls), 1);
}

static void test_close_returns_the_backend_result(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);

    int fd = open_handle(&t, 3);
    close_result = -EIO;
    CHECK_INT(duneos_vfs_fd_close(&t, fd), -EIO);
    CHECK_INT(duneos_vfs_fd_count(&t), 0);

    duneos_vfs_target_t tg = { .backend = &be_noclose };
    fd = duneos_vfs_fd_alloc(&t, &tg);
    CHECK_INT(duneos_vfs_fd_close(&t, fd), 0);
}

static bool match_even(int handle, void *ctx)
{
    (void)ctx;
    return handle % 2 == 0;
}

static void test_fd_mask_names_the_fds_of_one_backend_and_handle(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);
    duneos_vfs_target_t a = { .backend = &be, .handle = 10 };
    duneos_vfs_target_t b = { .backend = &be, .handle = 11 };
    duneos_vfs_target_t c = { .backend = &be_noclose, .handle = 12 };
    CHECK_INT(duneos_vfs_fd_alloc(&t, &a), 0);
    CHECK_INT(duneos_vfs_fd_alloc(&t, &b), 1);
    CHECK_INT(duneos_vfs_fd_alloc(&t, &c), 2);
    CHECK_INT(duneos_vfs_fd_dup(&t, 0, 5), 5);          /* a dup'd fd is named too */

    uint64_t want = ((uint64_t)1 << 0) | ((uint64_t)1 << 5);
    CHECK(duneos_vfs_fd_mask(&t, &be, match_even, NULL, false) == want);
    CHECK(duneos_vfs_fd_mask(&t, &be, match_even, NULL, true) == want);
    CHECK(duneos_vfs_fd_mask(&t, &be_noclose, match_even, NULL, false) == ((uint64_t)1 << 2));

    CHECK_INT(duneos_vfs_fd_close(&t, 0), 0);
    CHECK(duneos_vfs_fd_mask(&t, &be, match_even, NULL, false) == ((uint64_t)1 << 5));
    CHECK_INT(duneos_vfs_fd_close(&t, 5), 0);
    CHECK(duneos_vfs_fd_mask(&t, &be, match_even, NULL, false) == 0);
}

static void test_cloexec_is_per_fd_and_starts_clear(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);
    duneos_vfs_target_t a = { .backend = &be, .handle = 10 };
    CHECK_INT(duneos_vfs_fd_alloc(&t, &a), 0);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 0), 0);
    CHECK_INT(duneos_vfs_fd_set_cloexec(&t, 0, true), 0);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 0), 1);

    CHECK_INT(duneos_vfs_fd_dup(&t, 0, 3), 3);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 3), 0);
    CHECK_INT(duneos_vfs_fd_dup2(&t, 0, 4), 4);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 4), 0);

    CHECK_INT(duneos_vfs_fd_set_cloexec(&t, 4, true), 0);
    CHECK_INT(duneos_vfs_fd_dup2(&t, 0, 4), 4);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 4), 0);

    CHECK_INT(duneos_vfs_fd_close(&t, 0), 0);
    CHECK_INT(duneos_vfs_fd_alloc(&t, &a), 0);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 0), 0);

    CHECK_INT(duneos_vfs_fd_set_cloexec(&t, 0, false), 0);
    CHECK_INT(duneos_vfs_fd_get_cloexec(&t, 9), -EBADF);
    CHECK_INT(duneos_vfs_fd_set_cloexec(&t, -1, true), -EBADF);
}

/* One task allocates and closes fds while another replaces an occupied fd 1: fd 1 is
 * never free, so the allocator never receives it. */
#define SWAPS 20000

typedef struct {
    duneos_vfs_fdtable_t *t;
    atomic_int            stop;
    int                   got_fd1;
    int                   opens, closes_done;
} race_t;

static void *alloc_loop(void *arg)
{
    race_t *r = arg;
    while (!atomic_load(&r->stop)) {
        int fd = open_handle(r->t, 500);
        if (fd == 1) r->got_fd1++;
        if (fd >= 0) {
            r->opens++;
            if (duneos_vfs_fd_close(r->t, fd) == 0) r->closes_done++;
        }
    }
    return NULL;
}

static void test_replacing_fd1_never_exposes_it_as_free(void)
{
    duneos_vfs_fdtable_t t;
    reset(&t);
    CHECK_INT(open_handle(&t, 0), 0);
    CHECK_INT(open_handle(&t, 1), 1);
    CHECK_INT(open_handle(&t, 2), 2);

    race_t r = { .t = &t };
    pthread_t th;
    pthread_create(&th, NULL, alloc_loop, &r);

    int swaps = 0;
    for (int i = 0; i < SWAPS; i++) {
        int tmp = open_handle(&t, 1000 + i % 100);
        if (tmp < 0) continue;
        if (tmp == 1) {
            swaps++;
            continue;
        }
        if (duneos_vfs_fd_dup2(&t, tmp, 1) == 1) swaps++;
        CHECK_INT(duneos_vfs_fd_close(&t, tmp), 0);
    }
    atomic_store(&r.stop, 1);
    pthread_join(th, NULL);

    CHECK(swaps >= 10000);
    CHECK_INT(r.got_fd1, 0);
    CHECK_INT(r.closes_done, r.opens);
    CHECK_INT(atomic_load(&closes_of_500), r.opens);
    duneos_vfs_target_t tg;
    CHECK_INT(duneos_vfs_fd_get(&t, 1, &tg), 0);
}

int main(void)
{
    test_cloexec_is_per_fd_and_starts_clear();
    test_fd_mask_names_the_fds_of_one_backend_and_handle();
    test_lowest_free_first();
    test_the_65th_open_is_emfile();
    test_ebadf();
    test_dupfd_takes_the_lowest_free_from_min();
    test_dup2_closes_a_handle_once();
    test_dup2_onto_an_open_fd_closes_what_it_named();
    test_dup_chain_closes_on_the_last_fd();
    test_close_returns_the_backend_result();
    test_replacing_fd1_never_exposes_it_as_free();
    return t_report("test_vfs_fdtable");
}
