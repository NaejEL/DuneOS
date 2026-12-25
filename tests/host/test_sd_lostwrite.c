/*
 * A failed CMD25 is not acknowledged (kernel/duneos_kernel/include/duneos/sd_lostwrite.h).
 *
 * idf_write() replays sdmmc_write_sectors_dma of ESP-IDF 6.1.1 (sdmmc_cmd.c:560-646) over the
 * same wrapper vfs.c puts around every card command: the command goes to the fake bus, or is
 * answered by sdlw_before() without reaching it. With the wrapper off, the replay returns OK
 * for a write whose CMD25 failed, which is the defect.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "duneos/sd_lostwrite.h"
#include "tassert.h"

#define E_TIMEOUT 0x107
#define E_CRC     0x109

static sdlw_t   w;
static bool     sdmmc_style;   /* the host returns 0 and leaves the failure in cmd->error */
static int      cmd_error;
static bool     hook_on;
static int      bus_log[64];
static const void *bus_task[64];
static int      bus_n;
static int      cmd25_err;         /* what the next CMD25 answers */
static int      cmd25_fails_left;  /* CMD25 fail this many times, then succeed */

static void reset(void)
{
    memset(&w, 0, sizeof w);
    sdmmc_style = false;
    hook_on = true;
    bus_n = 0;
    cmd25_err = E_TIMEOUT;
    cmd25_fails_left = 1;
}

static int bus(const void *task, uint8_t op)
{
    bus_log[bus_n] = op;
    bus_task[bus_n++] = task;
    cmd_error = 0;
    if (op == SDLW_CMD_WRITE_MULTIPLE && cmd25_fails_left > 0) {
        cmd25_fails_left--;
        if (sdmmc_style) { cmd_error = cmd25_err; return 0; }
        return cmd25_err;
    }
    return 0;
}

/* sd_transaction_guarded() of vfs.c */
static int guarded(const void *task, uint8_t op)
{
    if (hook_on) {
        int r = sdlw_before(&w, task, op);
        if (r) return r;
    }
    int err = bus(task, op);
    int res = sdlw_result(err, cmd_error);
    if (hook_on) sdlw_after(&w, task, op, res);
    /* sdmmc_send_cmd: a nonzero do_transaction wins, else cmd->error is what the caller gets */
    return res;
}

static int count_op(int op)
{
    int n = 0;
    for (int i = 0; i < bus_n; i++) n += bus_log[i] == op;
    return n;
}

/* sdmmc_write_sectors_dma: CMD25, CMD13, and on an error CMD13s while the card is busy
 * (SD mode) and the ACMD22 pair, whose answer replaces the error. */
static int idf_write(const void *task, int idle_polls)
{
    int err = guarded(task, SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded(task, SDLW_CMD_SEND_STATUS);
    if (err) {
        for (int i = 0; i < idle_polls; i++) (void)guarded(task, SDLW_CMD_SEND_STATUS);
        err = guarded(task, SDLW_CMD_APP_CMD);
        if (!err) err = guarded(task, 22);
        return err;
    }
    return 0;
}

/* sdmmc_write_sectors: the buffer that cannot be used directly is written in chunks. */
static int idf_write_chunks(const void *task, int chunks)
{
    int err = 0;
    for (int i = 0; i < chunks; i++) {
        err = idf_write(task, 0);
        if (err) break;
    }
    return err;
}

static void test_the_defect_today(void)
{
    reset();
    hook_on = false;
    CHECK_INT(idf_write("A", 0), 0);
    CHECK_INT(count_op(22), 1);
}

static void test_a_failed_cmd25_reaches_the_caller_and_acmd22_is_never_sent(void)
{
    reset();
    CHECK_INT(idf_write("A", 0), E_TIMEOUT);
    CHECK_INT(count_op(55), 0);
    CHECK_INT(count_op(22), 0);
    CHECK_INT(count_op(25), 1);
    CHECK_INT(count_op(13), 1);
}

static void test_the_original_error_is_kept(void)
{
    reset();
    cmd25_err = E_CRC;
    CHECK_INT(idf_write("A", 0), E_CRC);
}

static void test_the_status_polls_of_sd_mode_do_not_end_the_memo(void)
{
    reset();
    CHECK_INT(idf_write("A", 7), E_TIMEOUT);
    CHECK_INT(count_op(22), 0);
}

static void test_the_chunk_loop_stops_at_the_first_failure(void)
{
    reset();
    cmd25_fails_left = 1;
    CHECK_INT(idf_write_chunks("A", 3), E_TIMEOUT);
    CHECK_INT(count_op(25), 1);
    reset();
    hook_on = false;
    CHECK_INT(idf_write_chunks("A", 3), 0);
    CHECK_INT(count_op(25), 3);
}

static void test_a_write_that_works_is_untouched(void)
{
    reset();
    cmd25_fails_left = 0;
    CHECK_INT(idf_write("A", 0), 0);
    CHECK_INT(count_op(55), 0);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), 0);
    CHECK_INT(count_op(55), 1);
}

static void test_the_memo_is_used_once(void)
{
    reset();
    CHECK_INT(idf_write("A", 0), E_TIMEOUT);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), 0);
    CHECK_INT(count_op(55), 1);
}

static void test_another_command_ends_the_memo(void)
{
    reset();
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("A", 24);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), 0);
    CHECK_INT(count_op(55), 1);
}

static void test_a_new_cmd25_that_works_ends_the_memo(void)
{
    reset();
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), 0);
}

static void test_a_slow_card_does_not_lose_the_memo(void)
{
    reset();
    int err = guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(err, E_TIMEOUT);
    for (int i = 0; i < 40; i++) (void)guarded("A", SDLW_CMD_SEND_STATUS);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(count_op(55), 0);
}

static void test_sdmmc_failure_left_in_cmd_error_is_not_acknowledged(void)
{
    reset();
    sdmmc_style = true;
    CHECK_INT(idf_write("A", 0), E_TIMEOUT);
    CHECK_INT(count_op(22), 0);
    CHECK_INT(sdlw_result(0, E_CRC), E_CRC);
    CHECK_INT(sdlw_result(E_TIMEOUT, E_CRC), E_TIMEOUT);
    CHECK_INT(sdlw_result(0, 0), 0);

    reset();
    sdmmc_style = true;
    hook_on = false;
    CHECK_INT(idf_write("A", 0), 0);
    CHECK_INT(count_op(22), 1);
}

static void test_a_free_slot_is_taken_before_an_old_one_is_evicted(void)
{
    reset();
    cmd25_fails_left = 4;
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("B", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("C", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("D", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded("B", 24), 0);
    cmd25_fails_left = 1;
    (void)guarded("E", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(guarded("C", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(guarded("D", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(guarded("E", SDLW_CMD_APP_CMD), E_TIMEOUT);
}

static void test_two_tasks_interleaving_keep_their_own_memo(void)
{
    reset();
    cmd25_fails_left = 1;
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded("B", SDLW_CMD_APP_CMD), 0);
    CHECK_INT(guarded("B", 22), 0);
    CHECK_INT(guarded("B", SDLW_CMD_SEND_STATUS), 0);
    CHECK_INT(guarded("A", SDLW_CMD_SEND_STATUS), 0);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(count_op(55), 1);
    CHECK(bus_task[bus_n - 1] != NULL);

    reset();
    cmd25_fails_left = 2;
    (void)guarded("A", SDLW_CMD_WRITE_MULTIPLE);
    (void)guarded("B", SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded("B", SDLW_CMD_APP_CMD), E_TIMEOUT);
    CHECK_INT(guarded("A", SDLW_CMD_APP_CMD), E_TIMEOUT);
}

static void test_a_fifth_failing_task_replaces_the_oldest(void)
{
    reset();
    static const char *const t[5] = { "1", "2", "3", "4", "5" };
    cmd25_fails_left = 5;
    for (int i = 0; i < 5; i++) (void)guarded(t[i], SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded(t[0], SDLW_CMD_APP_CMD), 0);
    for (int i = 1; i < 5; i++) CHECK_INT(guarded(t[i], SDLW_CMD_APP_CMD), E_TIMEOUT);
}

static void test_a_task_with_no_identity_is_never_remembered(void)
{
    reset();
    (void)guarded(NULL, SDLW_CMD_WRITE_MULTIPLE);
    CHECK_INT(guarded(NULL, SDLW_CMD_APP_CMD), 0);
}

int main(void)
{
    test_the_defect_today();
    test_a_failed_cmd25_reaches_the_caller_and_acmd22_is_never_sent();
    test_the_original_error_is_kept();
    test_the_status_polls_of_sd_mode_do_not_end_the_memo();
    test_the_chunk_loop_stops_at_the_first_failure();
    test_a_write_that_works_is_untouched();
    test_the_memo_is_used_once();
    test_another_command_ends_the_memo();
    test_a_new_cmd25_that_works_ends_the_memo();
    test_a_slow_card_does_not_lose_the_memo();
    test_sdmmc_failure_left_in_cmd_error_is_not_acknowledged();
    test_a_free_slot_is_taken_before_an_old_one_is_evicted();
    test_two_tasks_interleaving_keep_their_own_memo();
    test_a_fifth_failing_task_replaces_the_oldest();
    test_a_task_with_no_identity_is_never_remembered();
    return t_report("test_sd_lostwrite");
}
