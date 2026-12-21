/*
 * exec_pool.c as the ESP32-S3 and ESP32-P4 build it: no overflow range (the Makefile and the
 * loader's CMakeLists define DUNEOS_EXEC_POOL_MAX_OVERFLOW as 0), so the pool carries none of the
 * overflow members.
 */

#include <errno.h>
#include <stddef.h>

#include "duneos/exec_pool.h"
#include "tassert.h"

static void test_the_pool_has_no_overflow_members_and_still_allocates(void)
{
    duneos_exec_pool_t p;
    size_t a, b;
    CHECK(sizeof(p) == sizeof(size_t) * 3u + sizeof(p.free));
    duneos_exec_pool_init(&p, 10000);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &a), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &b), 0);
    CHECK_INT(duneos_exec_pool_alloc(&p, 4000, &a), -ENOMEM);
    CHECK_INT(duneos_exec_pool_range_size(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_range_used(&p, 2), 0);
    CHECK_INT(duneos_exec_pool_used(&p), 8000);
    CHECK_INT(duneos_exec_pool_free(&p, b, 4000), 0);
    CHECK_INT(duneos_exec_pool_largest(&p), 6000);
}

int main(void)
{
    test_the_pool_has_no_overflow_members_and_still_allocates();
    return t_report("test_exec_pool_single");
}
