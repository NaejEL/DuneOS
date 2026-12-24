/*
 * POSIX-03 AC4 — duneos_api_t keeps the layout an ABI 9 app was built against.
 * Every member is a function pointer, so a member's place is its offset in
 * pointer-sized slots, which is the same on the host and on the target. A new
 * member may only be appended after the last one of its sub-table, or a new
 * sub-table after `sys`: the numbers below never move.
 */

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "duneos/api.h"
#include "duneos/slot_row.h"
#include "tassert.h"

#define SLOT(type, member) (offsetof(type, member) / sizeof(void *))
#define SLOTS(type)        (sizeof(type) / sizeof(void *))

static void test_fs(void)
{
    CHECK_INT(SLOT(duneos_fs_api_t, open), 0);
    CHECK_INT(SLOT(duneos_fs_api_t, close), 1);
    CHECK_INT(SLOT(duneos_fs_api_t, read), 2);
    CHECK_INT(SLOT(duneos_fs_api_t, write), 3);
    CHECK_INT(SLOT(duneos_fs_api_t, lseek), 4);
    CHECK_INT(SLOT(duneos_fs_api_t, fstat), 5);
    CHECK_INT(SLOT(duneos_fs_api_t, stat), 6);
    CHECK_INT(SLOT(duneos_fs_api_t, unlink), 7);
    CHECK_INT(SLOT(duneos_fs_api_t, rename), 8);
    CHECK_INT(SLOT(duneos_fs_api_t, dup), 9);
    CHECK_INT(SLOT(duneos_fs_api_t, dup2), 10);
    CHECK_INT(SLOT(duneos_fs_api_t, fcntl), 11);
    CHECK_INT(SLOT(duneos_fs_api_t, ioctl), 12);
    CHECK_INT(SLOT(duneos_fs_api_t, dprintf), 13);
    CHECK_INT(SLOT(duneos_fs_api_t, opendir), 14);
    CHECK_INT(SLOT(duneos_fs_api_t, readdir), 15);
    CHECK_INT(SLOT(duneos_fs_api_t, closedir), 16);
    CHECK_INT(SLOT(duneos_fs_api_t, mkdir), 17);
    CHECK_INT(SLOT(duneos_fs_api_t, rmdir), 18);
    CHECK_INT(SLOTS(duneos_fs_api_t), 19);
}

static void test_mem(void)
{
    CHECK_INT(SLOT(duneos_mem_api_t, malloc), 0);
    CHECK_INT(SLOT(duneos_mem_api_t, free), 1);
    CHECK_INT(SLOT(duneos_mem_api_t, realloc), 2);
    CHECK_INT(SLOT(duneos_mem_api_t, calloc), 3);
    CHECK_INT(SLOTS(duneos_mem_api_t), 4);
}

static void test_thread(void)
{
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_create), 0);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_join), 1);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_exit), 2);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_self), 3);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_mutex_init), 4);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_mutex_destroy), 5);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_mutex_lock), 6);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_mutex_trylock), 7);
    CHECK_INT(SLOT(duneos_thread_api_t, pthread_mutex_unlock), 8);
    CHECK_INT(SLOT(duneos_thread_api_t, sem_init), 9);
    CHECK_INT(SLOT(duneos_thread_api_t, sem_destroy), 10);
    CHECK_INT(SLOT(duneos_thread_api_t, sem_wait), 11);
    CHECK_INT(SLOT(duneos_thread_api_t, sem_trywait), 12);
    CHECK_INT(SLOT(duneos_thread_api_t, sem_post), 13);
    CHECK_INT(SLOTS(duneos_thread_api_t), 14);
}

static void test_time(void)
{
    CHECK_INT(SLOT(duneos_time_api_t, clock_gettime), 0);
    CHECK_INT(SLOT(duneos_time_api_t, gettimeofday), 1);
    CHECK_INT(SLOT(duneos_time_api_t, usleep), 2);
    CHECK_INT(SLOT(duneos_time_api_t, sleep), 3);
    CHECK_INT(SLOT(duneos_time_api_t, nanosleep), 4);
    CHECK_INT(SLOTS(duneos_time_api_t), 5);
}

static void test_sys(void)
{
    CHECK_INT(SLOT(duneos_sys_api_t, exit), 0);
    CHECK_INT(SLOT(duneos_sys_api_t, service_ready), 1);
    CHECK_INT(SLOT(duneos_sys_api_t, wdt_reset), 2);
    CHECK_INT(SLOT(duneos_sys_api_t, send), 3);
    CHECK_INT(SLOT(duneos_sys_api_t, recv), 4);
    CHECK_INT(SLOT(duneos_sys_api_t, supervisor_launch), 5);
    CHECK_INT(SLOT(duneos_sys_api_t, supervisor_running_count), 6);
    CHECK_INT(SLOT(duneos_sys_api_t, supervisor_list_slots), 7);
    CHECK_INT(SLOT(duneos_sys_api_t, supervisor_restart_by_name), 8);
    CHECK_INT(SLOT(duneos_sys_api_t, vfs_list_mounts), 9);
    CHECK_INT(SLOT(duneos_sys_api_t, vfs_flash_available), 10);
    CHECK_INT(SLOT(duneos_sys_api_t, vfs_sd_available), 11);
    CHECK_INT(SLOT(duneos_sys_api_t, loader_load), 12);
    CHECK_INT(SLOT(duneos_sys_api_t, loader_run), 13);
    CHECK_INT(SLOT(duneos_sys_api_t, loader_run_captured), 14);
    CHECK_INT(SLOT(duneos_sys_api_t, loader_unload), 15);
    CHECK_INT(SLOT(duneos_sys_api_t, loader_get_manifest), 16);
    CHECK_INT(SLOT(duneos_sys_api_t, esp_restart), 17);
    CHECK_INT(SLOT(duneos_sys_api_t, esp_get_free_heap_size), 18);
    CHECK_INT(SLOT(duneos_sys_api_t, errno_fn), 19);
    CHECK_INT(SLOTS(duneos_sys_api_t), 20);
}

/* The sub-tables sit one after the other behind `version`; measured from `fs`
 * so the host's wider padding after the 32-bit version does not matter. */
static void test_root(void)
{
    size_t fs = offsetof(duneos_api_t, fs);
    CHECK_INT((offsetof(duneos_api_t, mem) - fs) / sizeof(void *), 19);
    CHECK_INT((offsetof(duneos_api_t, thread) - fs) / sizeof(void *), 23);
    CHECK_INT((offsetof(duneos_api_t, time) - fs) / sizeof(void *), 37);
    CHECK_INT((offsetof(duneos_api_t, sys) - fs) / sizeof(void *), 42);
    CHECK_INT(offsetof(duneos_api_t, version), 0);
}

/* The slot row is written into an array the app owns: its 76 B never change. */
static void test_slot_row(void)
{
    CHECK_INT(sizeof(duneos_slot_info_t), 76);
    CHECK_INT(offsetof(duneos_slot_info_t, name), 0);
    CHECK_INT(offsetof(duneos_slot_info_t, active), 64);
    CHECK_INT(offsetof(duneos_slot_info_t, restart_policy), 68);
    CHECK_INT(offsetof(duneos_slot_info_t, restart_count), 72);

    enum { ROWS = 8, GUARD = 3, OLD_ROW = 76 };
    /* The layout an app built before any growth sizes its array with: 76 B a row, hard-coded. */
    static _Alignas(8) unsigned char raw[(GUARD + ROWS + GUARD) * OLD_ROW];
    memset(raw, 0xA5, sizeof raw);
    duneos_slot_info_t *rows = (duneos_slot_info_t *)(raw + GUARD * OLD_ROW);

    char name[32];
    int n = 0;
    for (int i = 0; i < ROWS + 5; i++) {
        snprintf(name, sizeof name, "app%d", i);
        const duneos_slot_src_t src = { name, i % 2 == 0, DUNEOS_RESTART_ALWAYS, (uint32_t)i };
        n = duneos_slot_row_put(rows, ROWS, n, &src);
    }
    CHECK_INT(n, ROWS);
    for (int i = 0; i < ROWS; i++) {
        snprintf(name, sizeof name, "app%d", i);
        CHECK_INT(strcmp(rows[i].name, name), 0);
        CHECK_INT(rows[i].restart_count, i);
    }
    int intact = 1;
    for (size_t i = 0; i < GUARD * OLD_ROW; i++) intact &= raw[i] == 0xA5;
    for (size_t i = (GUARD + ROWS) * OLD_ROW; i < sizeof raw; i++) intact &= raw[i] == 0xA5;
    CHECK_INT(intact, 1);
}

int main(void)
{
    test_slot_row();
    test_fs();
    test_mem();
    test_thread();
    test_time();
    test_sys();
    test_root();
    return t_report("test_api_layout");
}
