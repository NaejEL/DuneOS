/*
 * test_boot_core.c — the SDK-neutral boot core (kernel/duneos_boot/duneos_boot.c),
 * compiled unmodified without ESP_PLATFORM against a fake platform and fake kernel
 * and loader entry points. The recorded calls are the contract: the sixteen steps of
 * the boot, in order, and the log text each failure leaves.
 */
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "board_config.h"
#include "duneos/abi.h"
#include "duneos/ambient.h"
#include "duneos/boot.h"
#include "duneos/hal_gpio.h"
#include "duneos/init.h"
#include "duneos/loader.h"
#include "duneos/osal.h"
#include "duneos/hal_sleep.h"
#include "duneos/platform.h"
#include "duneos/twdt_report.h"
#include "tassert.h"

#define LOG_MAX   64
#define LOG_LEN   200
#define CALL_MAX  64

static char s_calls[CALL_MAX][LOG_LEN];
static int  s_ncalls;
static char s_logs[LOG_MAX][LOG_LEN];
static int  s_nlogs;

static char s_tmpdir[64];
static char s_stack_file[96];
static int  s_real_opens;
static int  s_foreign_paths;
static int  s_mkdirs;

static jmp_buf s_idle;
static int     s_in_boot;

static struct {
    int                  vfs_rc;
    int                  supervisor_rc;
    int                  init_load_rc;
    int                  init_run_rc;
    int                  scan_count;
    int                  launch_rc;
    duneos_reset_cause_t cause;
    duneos_sleep_wake_t  wake;
    int                  wake_pin;
    const char          *section;
    int                  have_twdt;
    uint32_t             stack_total;
    uint32_t             high_water;
} s_cfg;

static void call(const char *fmt, ...)
{
    if (s_ncalls >= CALL_MAX) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_calls[s_ncalls++], LOG_LEN, fmt, ap);
    va_end(ap);
}

static int called(const char *name)
{
    for (int i = 0; i < s_ncalls; i++)
        if (strcmp(s_calls[i], name) == 0) return 1;
    return 0;
}

static int logged(const char *line)
{
    for (int i = 0; i < s_nlogs; i++)
        if (strcmp(s_logs[i], line) == 0) return 1;
    return 0;
}

void klog_write(char level, const char *tag, const char *fmt, ...)
{
    (void)tag;
    if (s_nlogs >= LOG_MAX) return;
    char body[LOG_LEN - 4];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(body, sizeof(body), fmt, ap);
    va_end(ap);
    snprintf(s_logs[s_nlogs++], LOG_LEN, "%c %s", level, body);
}

void klog_capture_rom_output(void)            { call("capture_rom_output"); }
void duneos_liveness_guard_start(void)        { call("liveness_start"); }
void duneos_liveness_guard_test_hook(void)    { call("liveness_test_hook"); }
void duneos_meminfo_mark(int phase)           { call("meminfo_mark(%d)", phase); }
void duneos_platform_early_console(void)      { call("early_console"); }
void duneos_loader_init(void)                 { call("loader_init"); }

const char *duneos_liveness_guard_take_boot_report(void)
{
    call("liveness_take_report");
    return s_cfg.section;
}

bool twdt_hook_take_boot_line(char *buf, size_t len)
{
    call("twdt_take_line");
    if (!s_cfg.have_twdt) return false;
    snprintf(buf, len, "previous reset: task watchdog — starved: idle0");
    return true;
}

duneos_reset_cause_t duneos_platform_reset_cause(void)
{
    call("reset_cause");
    return s_cfg.cause;
}

/* Not traced: the wake line is not part of the boot order the tests pin down. */
duneos_sleep_wake_t duneos_hal_sleep_wake(int *pin)
{
    if (pin) *pin = s_cfg.wake_pin;
    return s_cfg.wake;
}

uint32_t duneos_platform_boot_stack_bytes(void)
{
    call("stack_total");
    return s_cfg.stack_total;
}

int duneos_hal_gpio_set_dir(int pin, duneos_gpio_dir_t dir)
{
    call("gpio_set_dir(%d,%d)", pin, (int)dir);
    return 0;
}

int duneos_hal_gpio_set_level(int pin, int level)
{
    call("gpio_set_level(%d,%d)", pin, level);
    return 0;
}

void osal_delay_ms(uint32_t ms)               { call("delay_ms(%u)", (unsigned)ms); }

uint32_t osal_task_stack_high_water(osal_task_t task)
{
    (void)task;
    call("stack_high_water");
    return s_cfg.high_water;
}

void duneos_task_delay_ms(uint32_t ms)
{
    (void)ms;
    call("idle");
    if (s_in_boot) longjmp(s_idle, 1);
}

int duneos_vfs_init(void)
{
    call("vfs_init");
    return s_cfg.vfs_rc;
}

int duneos_supervisor_init(void)
{
    call("supervisor_init");
    return s_cfg.supervisor_rc;
}

int duneos_init_load(duneos_init_config_t *cfg)
{
    (void)cfg;
    call("init_load");
    return s_cfg.init_load_rc;
}

int duneos_init_run(const duneos_init_config_t *cfg)
{
    (void)cfg;
    call("init_run");
    return s_cfg.init_run_rc;
}

esp_err_t duneos_loader_scan(duneos_app_info_t *list, int max, int *found)
{
    (void)max;
    call("loader_scan");
    memset(list, 0, sizeof(*list));
    strcpy(list[0].path, "/bin/hello.dap");
    strcpy(list[0].meta.name, "hello");
    strcpy(list[0].meta.version, "1.2.3");
    *found = s_cfg.scan_count;
    return 0;
}

const duneos_app_info_t *duneos_loader_select(const duneos_app_info_t *list, int count)
{
    (void)count;
    call("loader_select");
    return &list[0];
}

int duneos_supervisor_launch(const char *path)
{
    call("launch(%s)", path);
    return s_cfg.launch_rc;
}

/* The core publishes into /tmp/state: keep every real write inside the test's own
 * directory (--wrap=mkdir,--wrap=open in the Makefile). */
extern int __real_open(const char *path, int flags, ...);

int __wrap_mkdir(const char *path, mode_t mode)
{
    (void)mode;
    s_mkdirs++;
    call("mkdir(%s)", path);
    return 0;
}

int __wrap_open(const char *path, int flags, ...)
{
    va_list ap;
    va_start(ap, flags);
    int mode = (flags & O_CREAT) ? va_arg(ap, int) : 0;
    va_end(ap);
    call("open(%s)", path);
    if (strcmp(path, AMBIENT_STACK_PATH) != 0) {
        s_foreign_paths++;
        errno = EACCES;
        return -1;
    }
    s_real_opens++;
    return __real_open(s_stack_file, flags, mode);
}

static void reset_state(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    s_cfg.init_load_rc  = 0;
    s_cfg.init_run_rc   = 2;
    s_cfg.scan_count    = 1;
    s_cfg.stack_total   = 5632;
    s_cfg.high_water    = 1164;
    s_cfg.cause         = DUNEOS_RESET_OTHER;
    s_ncalls = s_nlogs = 0;
    unlink(s_stack_file);
}

/* 1 when the boot returned, 0 when it idled. */
static int run_boot(void)
{
    s_in_boot = 1;
    int returned = 0;
    if (setjmp(s_idle) == 0) {
        duneos_boot_run();
        returned = 1;
    }
    s_in_boot = 0;
    return returned;
}

static int read_stack_mark(ambient_stack_t *out)
{
    FILE *f = fopen(s_stack_file, "rb");
    if (!f) return 0;
    size_t n = fread(out, 1, sizeof(*out), f);
    fclose(f);
    return n == sizeof(*out);
}

static void test_nominal_is_the_sixteen_steps_in_order(void)
{
    reset_state();
    CHECK_INT(run_boot(), 1);

    static const char *const want[] = {
        "meminfo_mark(0)",
        "capture_rom_output",
        "liveness_start",
        "early_console",
#ifdef DUNEOS_BOARD_HOLD_LOW_PINS
        "gpio_set_dir(25,1)",
        "gpio_set_level(25,0)",
#endif
        "gpio_set_dir(10,1)",
        "gpio_set_level(10,1)",
        "delay_ms(50)",
        "vfs_init",
        "reset_cause",
        "liveness_take_report",
        "twdt_take_line",
        "liveness_test_hook",
        "loader_init",
        "supervisor_init",
        "meminfo_mark(1)",
        "init_load",
        "init_run",
        "stack_high_water",
        "stack_total",
        "mkdir(" AMBIENT_STATE_DIR ")",
        "open(" AMBIENT_STACK_PATH ")",
    };
    int n = (int)(sizeof(want) / sizeof(want[0]));
    CHECK_INT(s_ncalls, n);
    for (int i = 0; i < n && i < s_ncalls; i++) CHECK_STR(s_calls[i], want[i]);
    CHECK(!called("idle"));

    char banner[LOG_LEN];
    snprintf(banner, sizeof(banner), "I DuneOS %s (ABI v%d)",
             DUNEOS_VERSION_STRING, DUNEOS_ABI_VERSION);
    CHECK(logged(banner));
    CHECK(!logged("W nothing to run"));
}

static void test_vfs_failure_idles_before_the_loader(void)
{
    reset_state();
    s_cfg.vfs_rc = -EIO;
    CHECK_INT(run_boot(), 0);
    CHECK(logged("E VFS init failed — see the error above; kernel idle"));
    CHECK(logged("I kernel idle"));
    CHECK(called("idle"));
    CHECK(!called("loader_init"));
    CHECK(!called("supervisor_init"));
}

static void test_supervisor_failure_idles_before_the_services(void)
{
    reset_state();
    s_cfg.supervisor_rc = -ENOMEM;
    CHECK_INT(run_boot(), 0);
    CHECK(logged("E supervisor init failed"));
    CHECK(called("loader_init"));
    CHECK(called("idle"));
    CHECK(!called("meminfo_mark(1)"));
    CHECK(!called("init_load"));
}

static void test_missing_init_yaml_falls_back_to_autoboot(void)
{
    reset_state();
    s_cfg.init_load_rc = -ENOENT;
    CHECK_INT(run_boot(), 1);
    CHECK(logged("I no init.yaml — using autoboot fallback"));
    CHECK(logged("I autoboot: launching 'hello' v1.2.3"));
    CHECK(!called("init_run"));

    int scan = -1, select = -1, launch = -1;
    for (int i = 0; i < s_ncalls; i++) {
        if (strcmp(s_calls[i], "loader_scan") == 0)   scan = i;
        if (strcmp(s_calls[i], "loader_select") == 0) select = i;
        if (strcmp(s_calls[i], "launch(/bin/hello.dap)") == 0) launch = i;
    }
    CHECK(scan >= 0 && scan < select && select < launch);
}

static void test_a_broken_init_yaml_says_why_and_falls_back(void)
{
    reset_state();
    s_cfg.init_load_rc = -EIO;
    CHECK_INT(run_boot(), 1);
    char want[LOG_LEN];
    snprintf(want, sizeof(want), "W init.yaml load error: %s — using autoboot fallback",
             strerror(EIO));
    CHECK(logged(want));
    CHECK(called("loader_scan"));
}

static void test_no_apps_found_is_nothing_to_run(void)
{
    reset_state();
    s_cfg.init_load_rc = -ENOENT;
    s_cfg.scan_count   = 0;
    CHECK_INT(run_boot(), 0);
    CHECK(logged("W no apps found in /bin, /sd/bin or /sd/apps"));
    CHECK(logged("W nothing to run"));
    CHECK(!called("loader_select"));
}

static void test_a_failed_autoboot_launch_still_publishes_the_stack_mark(void)
{
    reset_state();
    s_cfg.init_load_rc = -ENOENT;
    s_cfg.launch_rc    = -ENOENT;
    CHECK_INT(run_boot(), 0);

    char want[LOG_LEN];
    snprintf(want, sizeof(want), "E launch failed: %s", strerror(ENOENT));
    CHECK(logged(want));
    CHECK(logged("W nothing to run"));
    CHECK(called("stack_high_water"));

    int mark = -1, idle = -1;
    for (int i = 0; i < s_ncalls; i++) {
        if (strcmp(s_calls[i], "open(" AMBIENT_STACK_PATH ")") == 0) mark = i;
        if (strcmp(s_calls[i], "idle") == 0) idle = i;
    }
    CHECK(mark >= 0 && mark < idle);
}

static void test_the_stack_mark_is_the_real_total_less_the_free_bytes(void)
{
    reset_state();
    CHECK_INT(run_boot(), 1);
    ambient_stack_t st = { 0 };
    CHECK(read_stack_mark(&st));
    CHECK_INT(st.total, 5632);
    CHECK_INT(st.peak, 4468);

    reset_state();
    s_cfg.high_water = 6000;
    CHECK_INT(run_boot(), 1);
    CHECK(read_stack_mark(&st));
    CHECK_INT(st.total, 5632);
    CHECK_INT(st.peak, 0);
}

static void expect_reset_line(duneos_reset_cause_t cause, const char *section,
                              int have_twdt, const char *want)
{
    reset_state();
    s_cfg.cause     = cause;
    s_cfg.section   = section;
    s_cfg.have_twdt = have_twdt;
    CHECK_INT(run_boot(), 1);
    if (want) CHECK(logged(want));
    int resets = 0;
    for (int i = 0; i < s_nlogs; i++)
        if (strncmp(s_logs[i], "W ", 2) == 0 && strstr(s_logs[i], "reset")) resets++;
    CHECK_INT(resets, want ? 1 : 0);
}

static void test_each_reset_cause_has_its_own_line(void)
{
    expect_reset_line(DUNEOS_RESET_OTHER, NULL, 0, NULL);
    expect_reset_line(DUNEOS_RESET_INT_WDT, NULL, 0, "W previous reset: interrupt watchdog");
    expect_reset_line(DUNEOS_RESET_PANIC, NULL, 0, "W previous reset: panic");
    expect_reset_line(DUNEOS_RESET_TASK_WDT, NULL, 0, "W previous reset: task watchdog");
}

static void test_a_deep_sleep_wake_names_its_source_and_is_not_a_warning(void)
{
    static const struct { duneos_sleep_wake_t wake; int pin; const char *want; } cases[] = {
        { DUNEOS_SLEEP_WAKE_PIN,   6,  "I previous reset: deep sleep wake (pin 6)" },
        { DUNEOS_SLEEP_WAKE_PIN,   0,  "I previous reset: deep sleep wake (pin 0)" },
        { DUNEOS_SLEEP_WAKE_TIMER, -1, "I previous reset: deep sleep wake (timer)" },
        { DUNEOS_SLEEP_WAKE_OTHER, -1, "I previous reset: deep sleep wake" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_state();
        s_cfg.cause    = DUNEOS_RESET_DEEP_SLEEP;
        s_cfg.wake     = cases[i].wake;
        s_cfg.wake_pin = cases[i].pin;
        CHECK_INT(run_boot(), 1);
        CHECK(logged(cases[i].want));
        for (int n = 0; n < s_nlogs; n++)
            CHECK(!(strncmp(s_logs[n], "W ", 2) == 0 && strstr(s_logs[n], "reset")));
    }
}

static void test_the_task_watchdog_report_is_only_for_the_task_watchdog(void)
{
    expect_reset_line(DUNEOS_RESET_TASK_WDT, NULL, 1,
                      "W previous reset: task watchdog — starved: idle0");
    expect_reset_line(DUNEOS_RESET_PANIC, NULL, 1, "W previous reset: panic");
}

static void test_a_pending_liveness_section_takes_precedence(void)
{
    expect_reset_line(DUNEOS_RESET_TASK_WDT, "sd/mount", 1,
                      "W previous reset: liveness watchdog, section 'sd/mount'");
    expect_reset_line(DUNEOS_RESET_OTHER, "sd/mount", 0,
                      "W previous reset: liveness watchdog, section 'sd/mount'");
}

static void test_nothing_is_written_outside_the_test_directory(void)
{
    reset_state();
    s_real_opens = s_foreign_paths = s_mkdirs = 0;
    CHECK_INT(run_boot(), 1);
    CHECK_INT(s_foreign_paths, 0);
    CHECK_INT(s_real_opens, 1);
    CHECK_INT(s_mkdirs, 1);
    struct stat st;
    CHECK_INT(stat(s_stack_file, &st), 0);
    CHECK(strncmp(s_stack_file, s_tmpdir, strlen(s_tmpdir)) == 0);
}

int main(void)
{
    snprintf(s_tmpdir, sizeof(s_tmpdir), "boot_core_XXXXXX");
    if (!mkdtemp(s_tmpdir)) {
        perror("mkdtemp");
        return 1;
    }
    snprintf(s_stack_file, sizeof(s_stack_file), "%s/stack", s_tmpdir);

    test_nominal_is_the_sixteen_steps_in_order();
    test_vfs_failure_idles_before_the_loader();
    test_supervisor_failure_idles_before_the_services();
    test_missing_init_yaml_falls_back_to_autoboot();
    test_a_broken_init_yaml_says_why_and_falls_back();
    test_no_apps_found_is_nothing_to_run();
    test_a_failed_autoboot_launch_still_publishes_the_stack_mark();
    test_the_stack_mark_is_the_real_total_less_the_free_bytes();
    test_each_reset_cause_has_its_own_line();
    test_a_deep_sleep_wake_names_its_source_and_is_not_a_warning();
    test_the_task_watchdog_report_is_only_for_the_task_watchdog();
    test_a_pending_liveness_section_takes_precedence();
    test_nothing_is_written_outside_the_test_directory();

    unlink(s_stack_file);
    rmdir(s_tmpdir);
#ifdef DUNEOS_BOARD_HOLD_LOW_PINS
    return t_report("test_boot_core_hold_low");
#else
    return t_report("test_boot_core");
#endif
}
