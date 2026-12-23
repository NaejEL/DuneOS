/*
 * The `after:` ordering of duneos_init_run (kernel/duneos_kernel/src/init.c),
 * compiled unmodified against a fake supervisor. A predecessor that exits while
 * the init task is still launching the rest of the list (splash on the T-Embed)
 * must still release its dependents.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "duneos/init.h"
#include "duneos/klog.h"
#include "duneos/osal.h"
#include "duneos/supervisor.h"
#include "tassert.h"

#define LAUNCH_MAX 16

static duneos_exit_observer_fn s_observer;
static char s_launched[LAUNCH_MAX][64];
static int  s_n_launched;
static const char *s_exits_on_launch;   /* its launch ends in the same call */
static const char *s_fails_on_launch;   /* its launch is refused */

static int s_warnings;

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag; (void)fmt;
    if (level == 'W') s_warnings++;
}

osal_mutex_t osal_mutex_create(void) { return (osal_mutex_t)1; }
int  osal_mutex_lock(osal_mutex_t m) { (void)m; return 0; }
int  osal_mutex_unlock(osal_mutex_t m) { (void)m; return 0; }
void osal_delay_ms(uint32_t ms) { (void)ms; }

void duneos_supervisor_set_exit_observer(duneos_exit_observer_fn fn) { s_observer = fn; }

int duneos_supervisor_launch_policy(const char *path, duneos_restart_policy_t policy)
{
    (void)policy;
    if (s_fails_on_launch && strcmp(path, s_fails_on_launch) == 0) return -ENOENT;
    CHECK(s_n_launched < LAUNCH_MAX);
    strlcpy(s_launched[s_n_launched++], path, sizeof(s_launched[0]));
    if (s_exits_on_launch && strcmp(path, s_exits_on_launch) == 0 && s_observer) {
        const char *base = strrchr(path, '/');
        char name[32];
        strlcpy(name, base ? base + 1 : path, sizeof(name));
        char *dot = strstr(name, ".dap");
        if (dot) *dot = '\0';
        s_observer(name, 0);
    }
    return 0;
}

static void add(duneos_init_config_t *cfg, const char *path, const char *after)
{
    duneos_service_desc_t *s = &cfg->services[cfg->count++];
    memset(s, 0, sizeof(*s));
    strlcpy(s->path, path, sizeof(s->path));
    if (after) strlcpy(s->after, after, sizeof(s->after));
    s->restart = DUNEOS_RESTART_NO;
}

static bool was_launched(const char *path)
{
    for (int i = 0; i < s_n_launched; i++)
        if (strcmp(s_launched[i], path) == 0) return true;
    return false;
}

static void reset(const char *exits, const char *fails)
{
    s_observer = NULL;
    s_n_launched = 0;
    s_exits_on_launch = exits;
    s_fails_on_launch = fails;
}

static void build_boot(duneos_init_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    add(cfg, "/bin/splash.dap", NULL);
    add(cfg, "/bin/usb_shell.dap", NULL);
    add(cfg, "/bin/launcher.dap", "splash");
    add(cfg, "/bin/battery_daemon.dap", "splash");
}

static void test_predecessor_exits_during_launch_loop(void)
{
    static duneos_init_config_t cfg;
    build_boot(&cfg);
    reset("/bin/splash.dap", NULL);

    CHECK_INT(duneos_init_run(&cfg), 4);
    CHECK(was_launched("/bin/usb_shell.dap"));
    CHECK(was_launched("/bin/launcher.dap"));
    CHECK(was_launched("/bin/battery_daemon.dap"));
}

static void test_dependents_wait_for_a_running_predecessor(void)
{
    static duneos_init_config_t cfg;
    build_boot(&cfg);
    reset(NULL, NULL);

    CHECK_INT(duneos_init_run(&cfg), 4);
    CHECK(!was_launched("/bin/launcher.dap"));
    CHECK(s_observer != NULL);
    s_observer("splash", 0);
    CHECK(was_launched("/bin/launcher.dap"));
    CHECK(was_launched("/bin/battery_daemon.dap"));
}

static void test_failed_predecessor_releases_dependents(void)
{
    static duneos_init_config_t cfg;
    build_boot(&cfg);
    reset(NULL, "/bin/splash.dap");

    CHECK_INT(duneos_init_run(&cfg), 4);
    CHECK(was_launched("/bin/launcher.dap"));
    CHECK(was_launched("/bin/battery_daemon.dap"));
}

static void test_old_daemon_names_start_the_new_apps(void)
{
    static duneos_init_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    add(&cfg, "/bin/wifi_daemon.dap", NULL);
    add(&cfg, "/sd/bin/logd.dap", NULL);
    add(&cfg, "/bin/telnet_shell.dap", "wifi_daemon");
    add(&cfg, "/bin/launcher.dap", NULL);
    add(&cfg, "/bin/ntpd.dap", "logd");

    s_warnings = 0;
    CHECK_INT(duneos_init_rename_legacy(&cfg), 3);
    CHECK_INT(s_warnings, 3);
    CHECK_STR(cfg.services[0].path, "/bin/wpa_supplicant.dap");
    CHECK_STR(cfg.services[1].path, "/sd/bin/syslogd.dap");
    CHECK_STR(cfg.services[2].path, "/bin/telnetd.dap");
    CHECK_STR(cfg.services[2].after, "wpa_supplicant");
    CHECK_STR(cfg.services[3].path, "/bin/launcher.dap");
    CHECK_STR(cfg.services[4].after, "syslogd");
    CHECK_INT(duneos_init_rename_legacy(&cfg), 0);
    CHECK_INT(s_warnings, 3);

    static duneos_init_config_t one;
    memset(&one, 0, sizeof(one));
    add(&one, "/sd/apps/wifi_daemon.elf", NULL);
    s_warnings = 0;
    CHECK_INT(duneos_init_rename_legacy(&one), 1);
    CHECK_INT(s_warnings, 1);
    CHECK_STR(one.services[0].path, "/sd/apps/wpa_supplicant.elf");

    reset(NULL, NULL);
    CHECK_INT(duneos_init_run(&cfg), 5);
    CHECK(was_launched("/bin/wpa_supplicant.dap"));
    CHECK(!was_launched("/bin/wifi_daemon.dap"));
}

int main(void)
{
    test_predecessor_exits_during_launch_loop();
    test_dependents_wait_for_a_running_predecessor();
    test_failed_predecessor_releases_dependents();
    test_old_daemon_names_start_the_new_apps();
    return t_report("test_init_after");
}
