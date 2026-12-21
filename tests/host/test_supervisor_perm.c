/*
 * The call-time permission decision behind the interface-changing ioctls
 * (drivers/net/netdev_perm.c), compiled as shipped against a stub of the supervisor's attribution
 * rule (duneos_supervisor_current_owner). The decision, its one log line and its errno are the
 * shipped code's; which manifest the rule picks for a slot task, a captured run, a thread or an
 * unattributed task is the supervisor's, which the host cannot build, so the stub plays each
 * outcome of it.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "duneos/abi.h"
#include "duneos/klog.h"
#include "duneos/supervisor.h"
#include "tassert.h"

static struct {
    int         rc;
    uint32_t    perms;
    const char *name;
} owner;

static int  warns;
static char last_line[160];

int duneos_supervisor_current_owner(uint32_t *perms, const char **name)
{
    *perms = owner.perms;
    *name  = owner.name;
    return owner.rc;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag;
    if (level != 'W' && level != 'w') return;
    warns++;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(last_line, sizeof(last_line), fmt, ap);
    va_end(ap);
}

static void who(int rc, uint32_t perms, const char *name)
{
    owner.rc    = rc;
    owner.perms = perms;
    owner.name  = name;
    warns       = 0;
    last_line[0] = '\0';
}

static void test_a_slot_task_with_net_admin_is_permitted(void)
{
    who(0, DUNEOS_PERM_NET | DUNEOS_PERM_NET_ADMIN, "wifi_daemon");
    errno = 1234;
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET_ADMIN, "interface ioctl (write)"), 0);
    CHECK_INT(warns, 0);
    CHECK_INT(errno, 1234);
}

static void test_a_slot_task_without_it_is_refused_with_one_log_line(void)
{
    who(0, DUNEOS_PERM_NET, "ifconfig");
    errno = 1234;
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET_ADMIN, "interface ioctl (write)"),
              -EPERM);
    CHECK_INT(warns, 1);
    CHECK_INT(errno, 1234);
    CHECK(strstr(last_line, "app 'ifconfig'") != NULL);
    CHECK(strstr(last_line, "interface ioctl (write) denied") != NULL);
    CHECK(strstr(last_line, "NET_ADMIN") != NULL);
}

static void test_the_decision_follows_the_owner_a_captured_run_reports(void)
{
    /* The stub stands for the supervisor reporting the captured bin as owner (the shell holding NET_ADMIN is not consulted); the supervisor's own attribution is not built on the host. */
    who(0, DUNEOS_PERM_NET, "captured_bin");
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET_ADMIN, "x"), -EPERM);
    CHECK_INT(warns, 1);
    CHECK(strstr(last_line, "'captured_bin'") != NULL);

    who(0, DUNEOS_PERM_NET | DUNEOS_PERM_NET_ADMIN, "captured_bin");
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET_ADMIN, "x"), 0);
    CHECK_INT(warns, 0);
}

static void test_the_decision_for_an_owner_holding_no_permission(void)
{
    who(-ESRCH, 0, "tiT");
    errno = 77;
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET, "interface ioctl"), -EPERM);
    CHECK_INT(warns, 1);
    CHECK_INT(errno, 77);
    CHECK(strstr(last_line, "unattributed task 'tiT'") != NULL);
}

static void test_a_missing_name_and_label_are_tolerated(void)
{
    who(-ESRCH, 0, NULL);
    CHECK_INT(duneos_supervisor_perm_permit(DUNEOS_PERM_NET, NULL), -EPERM);
    CHECK(strstr(last_line, "'?'") != NULL);
    CHECK(strstr(last_line, "call denied") != NULL);
}

static void test_no_bit_needed_is_always_permitted(void)
{
    who(-ESRCH, 0, "x");
    CHECK_INT(duneos_supervisor_perm_permit(0, "nothing"), 0);
    CHECK_INT(warns, 0);
}

int main(void)
{
    test_a_slot_task_with_net_admin_is_permitted();
    test_a_slot_task_without_it_is_refused_with_one_log_line();
    test_the_decision_follows_the_owner_a_captured_run_reports();
    test_the_decision_for_an_owner_holding_no_permission();
    test_a_missing_name_and_label_are_tolerated();
    test_no_bit_needed_is_always_permitted();
    return t_report("test_supervisor_perm");
}
