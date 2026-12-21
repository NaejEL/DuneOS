/*
 * NET-RAM-04 AC7: the calibration build's per-step record of the largest single allocation and
 * of the largest free block before and after, from the shipped netmem.c built with
 * NETMEM_BRINGUP_PROBE against a fake allocator hook. The default build (test_netmem) has none.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/hal_heap.h"
#include "duneos/netmem.h"
#include "duneos/osal.h"
#include "tassert.h"

static size_t g_free, g_largest, g_alloc;
static char   g_line[200];
static int    g_lines;

void osal_mem_info(uint32_t flags, osal_mem_info_t *out)
{
    (void)flags;
    memset(out, 0, sizeof(*out));
    out->total_free   = g_free;
    out->largest_free = g_largest;
}

size_t hal_heap_largest_alloc_take(void)
{
    size_t v = g_alloc;
    g_alloc = 0;
    return v;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)level; (void)tag;
    va_list ap;
    va_start(ap, fmt);
    char line[200];
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (strncmp(fmt, "bring-up", 8) != 0) return;
    memcpy(g_line, line, sizeof(g_line));
    g_lines++;
}

static void test_a_step_logs_its_largest_allocation_and_the_largest_block_around_it(void)
{
    g_free = 70000; g_largest = 47104;
    netmem_mark_t m = netmem_begin();
    CHECK_INT(m.largest, 47104);
    g_alloc = 19000;
    g_free = 40000; g_largest = 36864;
    g_lines = 0;
    netmem_end(NETMEM_STEP_DRIVER_INIT, "", m);
    CHECK_INT(g_lines, 1);
    CHECK(strstr(g_line, "largest single allocation 19000 B") != NULL);
    CHECK(strstr(g_line, "47104 -> 36864 B") != NULL);
}

static void test_an_allocation_before_the_step_is_not_charged_to_it(void)
{
    g_free = 70000; g_largest = 47104;
    g_alloc = 30000;
    netmem_mark_t m = netmem_begin();
    CHECK_INT(g_alloc, 0);
    g_alloc = 4096;
    g_lines = 0;
    netmem_end(NETMEM_STEP_LWIP_START, "", m);
    CHECK_INT(g_lines, 1);
    CHECK(strstr(g_line, "largest single allocation 4096 B") != NULL);
}

int main(void)
{
    test_a_step_logs_its_largest_allocation_and_the_largest_block_around_it();
    test_an_allocation_before_the_step_is_not_charged_to_it();
    return t_report("test_netmem_bringup");
}
