/*
 * The shipped apps/system/bin/service/service.c against rows the kernel's own writer fills
 * (service_slots_kernel.c). A bin whose row is not the kernel's prints garbage from the second
 * row on; built with -fsanitize=address, a table longer than its array is an ASan report.
 */
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "tassert.h"

#define write    t_write
#define open     t_open
#define read     t_read
#define close    t_close
#define app_main service_app_main

static ssize_t t_write(int fd, const void *buf, size_t n);
static int     t_open(const char *path, int flags, ...);
static ssize_t t_read(int fd, void *buf, size_t n);
static int     t_close(int fd);

#include "../../apps/system/bin/service/service.c"

#undef write
#undef open
#undef read
#undef close

extern int    k_apps;
extern size_t k_row_size(void);

static jmp_buf s_exit;
static char    s_out[8192];
static size_t  s_len;

int duneos_supervisor_stop_by_name(const char *name)    { (void)name; return -ENOENT; }
int duneos_supervisor_start_by_name(const char *name)   { (void)name; return -ENOENT; }
int duneos_supervisor_restart_by_name(const char *name) { (void)name; return -ENOENT; }
int duneos_supervisor_launch(const char *path)          { (void)path; return -ENOENT; }

void duneos_exit(int code)
{
    longjmp(s_exit, code + 1);
}

static ssize_t t_write(int fd, const void *buf, size_t n)
{
    if (fd == STDOUT_FILENO && s_len + n < sizeof(s_out)) {
        memcpy(s_out + s_len, buf, n);
        s_len += n;
        s_out[s_len] = '\0';
    }
    return (ssize_t)n;
}

static int t_open(const char *path, int flags, ...)
{
    (void)flags;
    if (strcmp(path, DUNEOS_EXEC_ARGS_PATH) == 0) return 77;
    errno = ENOENT;
    return -1;
}

static ssize_t t_read(int fd, void *buf, size_t n)
{
    static const char args[] = "/\n2\nservice\n--status-all\n";
    (void)fd;
    if (n > sizeof(args) - 1) n = sizeof(args) - 1;
    memcpy(buf, args, n);
    return (ssize_t)n;
}

static int t_close(int fd) { (void)fd; return 0; }

static void test_the_row_is_the_frozen_one(void)
{
    CHECK_INT(sizeof(duneos_slot_info_t), 76);
    CHECK_INT(k_row_size(), 76);
}

/* `apps` running apps: the first MAX_ROWS of them, each row right. */
static void check_table(int apps)
{
    char want[sizeof(s_out)] = "";
    int  n = 0;
    for (int i = 0; i < apps && i < MAX_ROWS; i++) {
        char name[32];
        snprintf(name, sizeof(name), "app%d", i);
        n += snprintf(want + n, sizeof(want) - (size_t)n, " [ %c ]  %s\r\n", i % 2 == 0 ? '+' : '-', name);
    }
    k_apps   = apps;
    s_len    = 0;
    s_out[0] = '\0';
    int rc = setjmp(s_exit);
    if (rc == 0) service_app_main();
    CHECK_INT(rc, 0);
    CHECK_STR(s_out, want);
}

int main(void)
{
    test_the_row_is_the_frozen_one();
    check_table(2);
    check_table(MAX_ROWS);
    check_table(MAX_ROWS + 1);
    check_table(MAX_ROWS + 24);
    return t_report("test_service_slots");
}
