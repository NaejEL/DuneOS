/* The place an app's thread asks for, on the shipped osal_dsched.c and pthread.c over the PC port: the priority and
 * the core are the new thread's, and only that one's. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "duneos/osal.h"
#include "dsched_posix.h"
#include "tassert.h"
#include "thread_place_calls.h"

static void runner(void *arg)
{
    (void)arg;
    int cores = (int)osal_core_count(), top = (int)osal_max_priority();
    CHECK_INT(cores, DSCHED_POSIX_CORES);

    place_seen_t plain, s;
    CHECK_INT(place_default(&plain), 0);
    for (int core = 0; core < cores; core++) {
        CHECK_INT(place_run(5, core, &s), 0);
        CHECK_INT(s.level, DSCHED_LEVEL_FROM_OSAL(5));
        CHECK_INT(s.home, core);
        CHECK_INT(s.core, core);
        CHECK_INT(s.moved, 0);
    }
    CHECK_INT(place_run(top, -1, &s), 0);
    CHECK_INT(s.level, DSCHED_LEVEL_FROM_OSAL(top));
    CHECK_INT(place_run(0, cores - 1, &s), 0);
    CHECK_INT(s.level, plain.level);
    CHECK_INT(s.core, cores - 1);

    CHECK_INT(place_default(&s), 0);
    CHECK_INT(s.level, plain.level);
    CHECK_INT(s.home, plain.home);

    CHECK_INT(osal_thread_place_next(5, cores), -EINVAL);
    CHECK_INT(osal_thread_place_next(top + 1, 0), -EINVAL);
    CHECK_INT(osal_thread_place_next(-1, 0), -EINVAL);
    CHECK_INT(place_default(&s), 0);
    CHECK_INT(s.level, plain.level);
    dsched_posix_exit(t_report("test_dsched_thread_place"));
}

static void setup(void *arg)
{
    (void)arg;
    osal_task_config_t cfg = {
        .name = "runner", .func = runner, .stack_size = 65536, .priority = 3, .core_id = OSAL_CORE_ANY,
    };
    if (osal_dsched_start() != 0 || osal_task_create(&cfg, NULL) != 0) exit(2);
}

int main(void)
{
    alarm(60);
    dsched_posix_run(osal_dsched_hooks(), setup, NULL);
}
