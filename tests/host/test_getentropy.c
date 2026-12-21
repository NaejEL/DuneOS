/*
 * The kernel wrapper of getentropy(), the shipped entropy.c over a fake HAL and a fake
 * pointer check: its bounds, its pointer refusal and the fill.
 */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "duneos/hal_random.h"
#include "tassert.h"

static unsigned char g_fence[512];
static size_t g_fills, g_fill_len;

bool duneos_supervisor_check_app_writable_ptr(const void *ptr, size_t len)
{
    const unsigned char *p = ptr;
    return p >= g_fence && p + len <= g_fence + sizeof(g_fence);
}

void duneos_hal_random_fill(void *buf, size_t len)
{
    g_fills++;
    g_fill_len = len;
    memset(buf, 0xA5, len);
}

static void test_zero_length(void)
{
    g_fills = 0;
    errno = 0;
    CHECK_INT(duneos_getentropy(g_fence, 0), 0);
    CHECK_INT(g_fills, 0);
}

static void test_max_length_is_filled(void)
{
    memset(g_fence, 0, sizeof(g_fence));
    g_fills = 0;
    CHECK_INT(duneos_getentropy(g_fence, 256), 0);
    CHECK_INT(g_fills, 1);
    CHECK_INT(g_fill_len, 256);
    CHECK_INT(g_fence[0], 0xA5);
    CHECK_INT(g_fence[255], 0xA5);
    CHECK_INT(g_fence[256], 0);
}

static void test_over_the_maximum_is_refused(void)
{
    g_fills = 0;
    errno = 0;
    CHECK_INT(duneos_getentropy(g_fence, 257), -1);
    CHECK_INT(errno, EINVAL);
    CHECK_INT(g_fills, 0);
}

static void test_a_bad_buffer_is_refused(void)
{
    unsigned char outside[16];
    g_fills = 0;
    errno = 0;
    CHECK_INT(duneos_getentropy(outside, sizeof(outside)), -1);
    CHECK_INT(errno, EFAULT);
    CHECK_INT(g_fills, 0);
}

int main(void)
{
    test_zero_length();
    test_max_length_is_filled();
    test_over_the_maximum_is_refused();
    test_a_bad_buffer_is_refused();
    return t_report("test_getentropy");
}
