/*
 * test_float — the hard-float ABI of an ESP32-P4 app (PORT-P4-08), checked on the board.
 *
 *   test_float libm       sinf, cosf, expf, logf, powf, atan2f, floorf, fmaf, strtof
 *   test_float calls      float arguments, returns, structs, varargs, floats across kernel calls
 *   test_float threads    three pthreads and the main task on float series, against a reference
 *   test_float exit       duneos_exit(7) from a function holding float locals
 *   test_float captured   runs a captured copy of this file that fills the fs registers, then
 *                         leaves through duneos_exit; the host's floats must survive
 *
 * One `ok`/`FAIL` line per check, then `test_float: <n> checks, <m> failed`; exit status 0 on
 * success. On a soft-float cpu the same checks run through libgcc.
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <duneos/bin_args.h>

#include "duneos/libdune.h"
#include "tf.h"

extern int  dprintf(int fd, const char *fmt, ...);
extern int  duneos_loader_get_captured_exit_code(void);

#define SELF_PATH  "/bin/test_float.dap"
#define MODE_PATH  "/tmp/.tfloat_mode"
#define CAPTURED_EXIT 11
#define EXIT_CODE     7

static int s_checks, s_failed;

uint32_t tf_bits(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof u);
    return u;
}

uint32_t tf_dhi(double d)
{
    uint64_t u;
    memcpy(&u, &d, sizeof u);
    return (uint32_t)(u >> 32);
}

void tf_check(int ok, const char *name, uint32_t got, uint32_t want)
{
    s_checks++;
    if (ok) {
        dprintf(STDOUT_FILENO, "ok   %s\n", name);
        return;
    }
    s_failed++;
    dprintf(STDOUT_FILENO, "FAIL %s: got 0x%08x want 0x%08x\n", name,
            (unsigned)got, (unsigned)want);
}

int tf_failed(void) { return s_failed; }
int tf_checks(void) { return s_checks; }

static int finish(void)
{
    dprintf(STDOUT_FILENO, "test_float: %d checks, %d failed\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}

static __attribute__((noinline)) void exit_holding_floats(float a)
{
    volatile float keep = a * 2.0f;
    dprintf(STDOUT_FILENO, "ok   leaving through duneos_exit(%d), float local %d\n",
            EXIT_CODE, (int)keep);
    duneos_exit(EXIT_CODE);
}

static void write_mode(void)
{
    int fd = open(MODE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        (void)write(fd, "C", 1);
        close(fd);
    }
}

static int mode_present(void)
{
    int fd = open(MODE_PATH, O_RDONLY);
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

/* The captured copy: every fs register is overwritten, then the run is left by longjmp. */
static __attribute__((noinline)) void captured_body(void)
{
#if defined(__riscv_flen)
    const unsigned junk = 0x7FC0DEADu;
    __asm__ volatile(
        "fmv.w.x fs0,%0\n fmv.w.x fs1,%0\n fmv.w.x fs2,%0\n fmv.w.x fs3,%0\n"
        "fmv.w.x fs4,%0\n fmv.w.x fs5,%0\n fmv.w.x fs6,%0\n fmv.w.x fs7,%0\n"
        "fmv.w.x fs8,%0\n fmv.w.x fs9,%0\n fmv.w.x fs10,%0\n fmv.w.x fs11,%0\n"
        :: "r"(junk)
        : "fs0", "fs1", "fs2", "fs3", "fs4", "fs5", "fs6", "fs7", "fs8", "fs9", "fs10", "fs11");
#endif
    duneos_exit(CAPTURED_EXIT);
}

/* Twelve floats the compiler keeps in callee-saved registers across the captured run. */
static __attribute__((noinline)) int run_captured_copy(float seed)
{
    float f[12];
    for (int i = 0; i < 12; i++) f[i] = seed * (float)(i + 1) + 0.25f;

    write_mode();
    void *app = NULL;
    int rc = -1;
    if (duneos_loader_load(SELF_PATH, &app) == 0) {
        char  *out = NULL;
        size_t len = 0;
        if (duneos_loader_run_captured(app, &out, &len) == 0)
            rc = duneos_loader_get_captured_exit_code();
        free(out);
        duneos_loader_unload(app);
    }
    unlink(MODE_PATH);

    int same = 1;
    for (int i = 0; i < 12; i++)
        if (tf_bits(f[i]) != tf_bits(seed * (float)(i + 1) + 0.25f)) same = 0;
    tf_check(rc == CAPTURED_EXIT, "captured copy left through duneos_exit", (uint32_t)rc,
             CAPTURED_EXIT);
    tf_check(same, "host float locals unchanged after the captured run", 0, 0);
    return s_failed;
}

void app_main(void)
{
    if (mode_present()) {
        captured_body();
        return;
    }

    char  buf[DUNEOS_EXEC_ARGS_BUF_SIZE];
    char *argv[4], *cwd;
    int   argc = duneos_bin_args(buf, sizeof buf, &cwd, argv, 4);
    const char *cmd = argc >= 2 ? argv[1] : "";

    if (strcmp(cmd, "libm") == 0)          tf_libm();
    else if (strcmp(cmd, "calls") == 0)    tf_calls();
    else if (strcmp(cmd, "threads") == 0)  tf_threads();
    else if (strcmp(cmd, "captured") == 0) run_captured_copy(1.0f / 3.0f);
    else if (strcmp(cmd, "exit") == 0) {
        exit_holding_floats(21.0f);
        return;
    } else {
        dprintf(STDOUT_FILENO, "usage: test_float libm|calls|threads|exit|captured\n");
        duneos_exit(2);
        return;
    }
    int rc = finish();
    if (rc) duneos_exit(rc);
}
