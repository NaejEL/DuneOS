/*
 * apps/system/shell_core/shell_redir_policy.h — TMPFS-02: what the shell does
 * after a failed write into a pipeline scratch or a redirect target.
 */

#include "shell_redir_policy.h"
#include "tassert.h"

static void test_pipeline_aborts_on_failed_write(void)
{
    CHECK_INT(pipeline_continues(1), 0);
    CHECK_INT(pipeline_continues(0), 1);
}

static void test_tmp_targets_are_removed(void)
{
    CHECK_INT(redir_cleanup("/tmp/big", 0, 0, 0, 1), REDIR_UNLINK);
    CHECK_INT(redir_cleanup("/tmp/big", 0, 1, 4096, 1), REDIR_UNLINK);
    CHECK_INT(redir_cleanup("/tmp/big", 1, 0, 0, 1), REDIR_UNLINK);
}

static void test_append_restores_prior_size(void)
{
    CHECK_INT(redir_cleanup("/tmp/log", 1, 1, 123, 1), REDIR_TRUNCATE);
    CHECK_INT(redir_cleanup("/tmp/log", 1, 1, 0, 1), REDIR_TRUNCATE);
}

static void test_other_targets_keep_posix(void)
{
    CHECK_INT(redir_cleanup("/sd/out.txt", 0, 0, 0, 1), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/sd/out.txt", 1, 1, 10, 1), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/data/x", 0, 1, 10, 1), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/tmpx/y", 0, 0, 0, 1), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/tmp", 0, 0, 0, 1), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/tmp/", 0, 0, 0, 1), REDIR_KEEP);
}

static void test_success_touches_nothing(void)
{
    CHECK_INT(redir_cleanup("/tmp/big", 0, 0, 0, 0), REDIR_KEEP);
    CHECK_INT(redir_cleanup("/tmp/log", 1, 1, 123, 0), REDIR_KEEP);
}

static char g_log[1024];
static int  g_unlink_rc, g_trunc_rc;

static void log_add(const char *s) { strcat(g_log, s); strcat(g_log, ";"); }
static int  g_close_rc;
static int  f_close(void *c, int fd) { (void)c; char b[24]; sprintf(b, "close%d", fd); log_add(b); return g_close_rc; }
static int  f_unlink(void *c, const char *p) { (void)c; char b[96]; snprintf(b, sizeof b, "unlink:%s", p); log_add(b); return g_unlink_rc; }
static int  f_trunc(void *c, int fd, size_t n) { (void)c; char b[48]; sprintf(b, "trunc%d:%zu", fd, n); log_add(b); return g_trunc_rc; }
static void f_say(void *c, const char *l) { (void)c; char b[160]; snprintf(b, sizeof b, "say:%s", l); log_add(b); }

static const redir_ops_t FAKE = { NULL, f_close, f_unlink, f_trunc, f_say };

static void reset(void) { g_log[0] = 0; g_unlink_rc = 0; g_trunc_rc = 0; g_close_rc = 0; }

static void test_failed_scratch_stage_cleans_up_once(void)
{
    reset();
    redir_write_failed(&FAKE, 5, 0, "", 0, 0, 0, "/tmp/.pipe0_0", "/tmp/.pipe1_0");
    CHECK_STR(g_log, "close5;unlink:/tmp/.pipe0_0;unlink:/tmp/.pipe1_0;"
                     "say:" REDIR_DIAG_FAILED ";");
}

static void test_failed_gt_target_is_removed_after_close(void)
{
    reset();
    redir_write_failed(&FAKE, 7, 1, "/tmp/big", 0, 0, 0, "/tmp/.a", "/tmp/.b");
    CHECK_STR(g_log, "unlink:/tmp/.a;unlink:/tmp/.b;say:" REDIR_DIAG_FAILED ";"
                     "close7;unlink:/tmp/big;say:shell: /tmp/big removed (out of memory);");
}

static void test_failed_append_truncates_before_close(void)
{
    reset();
    redir_write_failed(&FAKE, 7, 1, "/tmp/log", 1, 1, 123, "/tmp/.a", "/tmp/.b");
    CHECK_STR(g_log, "unlink:/tmp/.a;unlink:/tmp/.b;say:" REDIR_DIAG_FAILED ";"
                     "trunc7:123;close7;say:shell: /tmp/log restored (out of memory);");
}

static void test_failed_restore_says_so(void)
{
    reset();
    g_trunc_rc = -1;
    redir_write_failed(&FAKE, 7, 1, "/tmp/log", 1, 1, 123, "/tmp/.a", "/tmp/.b");
    CHECK(strstr(g_log, "trunc7:123;close7;say:shell: /tmp/log could not be restored") != NULL);
}

static void test_failed_target_outside_tmp_is_only_closed(void)
{
    reset();
    redir_write_failed(&FAKE, 7, 1, "/sd/out", 0, 1, 10, "/tmp/.a", "/tmp/.b");
    CHECK_STR(g_log, "unlink:/tmp/.a;unlink:/tmp/.b;say:" REDIR_DIAG_FAILED ";close7;");
}

static void test_removal_failure_stays_silent(void)
{
    reset();
    g_unlink_rc = -1;
    redir_write_failed(&FAKE, 7, 1, "/tmp/big", 0, 0, 0, "/tmp/.a", "/tmp/.b");
    CHECK(strstr(g_log, "removed") == NULL);
    CHECK(strstr(g_log, "close7;unlink:/tmp/big;") != NULL);
}

static void test_failed_close_is_reported_with_the_path(void)
{
    reset();
    g_close_rc = -5;
    CHECK_INT(redir_close_checked(&FAKE, 9, "/sd/duneos-test/w.txt"), -5);
    CHECK_STR(g_log, "close9;say:shell: /sd/duneos-test/w.txt: write failed on close (error 5);");
}

static void test_successful_close_stays_silent(void)
{
    reset();
    CHECK_INT(redir_close_checked(&FAKE, 9, "/sd/x"), 0);
    CHECK_STR(g_log, "close9;");
}

int main(void)
{
    test_pipeline_aborts_on_failed_write();
    test_tmp_targets_are_removed();
    test_append_restores_prior_size();
    test_other_targets_keep_posix();
    test_success_touches_nothing();
    test_failed_scratch_stage_cleans_up_once();
    test_failed_gt_target_is_removed_after_close();
    test_failed_append_truncates_before_close();
    test_failed_restore_says_so();
    test_failed_target_outside_tmp_is_only_closed();
    test_removal_failure_stays_silent();
    test_failed_close_is_reported_with_the_path();
    test_successful_close_stays_silent();
    return t_report("test_shell_redir_policy");
}
