/*
 * qemu_captured — executable proof of TLSF-02 on the `dbt qemu` bench.
 *
 * One .dap, two roles. Autoboot launches it spawned, without a heap_size: that
 * is the host, a slot task with no pool of its own, like the shell. The host
 * loads this same file again and runs it captured (duneos_loader_run_captured)
 * on its own task, as the shell runs a bin. The captured copy tells itself from
 * the host by the mode byte the host leaves in /tmp/.qcap_mode.
 *
 * The captured copy leaks on purpose, then either returns from app_main
 * ('L') or leaves through duneos_exit ('X', the longjmp path). It checks that
 * its malloc is served by a bounded pool (an over-pool request is refused, a
 * leak shows in the slot's heap_used). The host checks, around a run, that the
 * slot has no pool again, and that repeated leaking runs leave the kernel heap
 * where they found it.
 *
 * Where no pool was carved (CONFIG_SPIRAM boards have no app arena) the run
 * stays on the kernel heap: the pool checks and the heap-drift check give way
 * to proving the run still comes back by both exit paths.
 *
 * Like qemu_smoke, the host drains /dev/klog to its stdout: klog.c forwards
 * only level 'E' to ESP_LOG, so the boot lines the bench asserts on reach the
 * emulated UART no other way.
 */

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/libdune.h"
#include "duneos/meminfo.h"

extern int dprintf(int fd, const char *fmt, ...);
extern int duneos_loader_get_captured_exit_code(void);

#define BANNER_BEGIN   "<<<DUNEOS-QEMU-CAPTURED klog begin>>>\r\n"
#define BANNER_END     "<<<DUNEOS-QEMU-CAPTURED klog end>>>\r\n"
#define MARKER_ENTERED "<<<DUNEOS-QEMU-CAPTURED app_main entered>>>\r\n"
#define MARKER_PASSED  "<<<DUNEOS-QEMU-CAPTURED every check passed>>>\r\n"

#define SELF_PATH     "/bin/qemu_captured.dap"
#define MODE_PATH     "/tmp/.qcap_mode"
#define APP_NAME      "qemu_captured"
#define MODE_RETURN   'L'
#define MODE_EXIT     'X'
#define EXIT_LEFT     7
#define LEAK_BLOCK    1024u
#define LEAK_BLOCKS   3u
#define LEAK_RUNS     4u
/* The runs leak LEAK_RUNS * LEAK_BLOCKS * LEAK_BLOCK bytes between them: well
 * over this, so a leak into the kernel heap cannot hide in it. */
#define HEAP_DRIFT    256u

/* Child exit codes: 0 is a pass, anything else names the check that failed. */
#define CHILD_NO_POOL    20
#define CHILD_NO_LEAK    21
#define CHILD_BIG_SERVED 22
#define CHILD_REALLOC_NULL_SERVED 23
#define CHILD_LEAK_REFUSED 24
#define CHILD_POOL_UNEXPECTED 25

static const char *s_failure;

static void fail(const char *what)
{
    if (!s_failure) s_failure = what;
}

static void emit(const char *s)
{
    write(STDOUT_FILENO, s, strlen(s));
}

static void emit_uart(const char *s)
{
    int fd = open("/dev/uart0", O_WRONLY);
    if (fd < 0) return;
    write(fd, s, strlen(s));
    close(fd);
}

/* Returns false when this app is not listed. */
static int self_mem(duneos_proc_mem_t *out)
{
    duneos_proc_mem_t p[8];
    int n = duneos_supervisor_list_mem(p, 8);
    for (int i = 0; i < n; i++) {
        if (strcmp(p[i].name, APP_NAME) == 0) {
            *out = p[i];
            return 1;
        }
    }
    return 0;
}

static char read_mode(void)
{
    char m = 0;
    int fd = open(MODE_PATH, O_RDONLY);
    if (fd < 0) return 0;
    if (read(fd, &m, 1) != 1) m = 0;
    close(fd);
    return m;
}

static int write_mode(char m)
{
    int fd = open(MODE_PATH, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    int ok = write(fd, &m, 1) == 1;
    close(fd);
    return ok ? 0 : -1;
}

/* A pool is carved from the app arena, which PSRAM boards do not have. */
static int pool_expected(void)
{
    duneos_meminfo_t mi;
    return duneos_meminfo(&mi) == 0 && mi.arena_size != 0;
}

static void captured_body(char mode)
{
    duneos_proc_mem_t m;
    if (!pool_expected()) {
        if (!self_mem(&m) || m.heap_size != 0) duneos_exit(CHILD_POOL_UNEXPECTED);
        void *p = malloc(LEAK_BLOCK);
        if (!p) duneos_exit(CHILD_LEAK_REFUSED);
        free(p);
        if (mode == MODE_EXIT) duneos_exit(EXIT_LEFT);
        return;
    }
    if (!self_mem(&m) || m.heap_size == 0) duneos_exit(CHILD_NO_POOL);
    dprintf(STDOUT_FILENO, "captured: pool %u B, used %u B\n",
            (unsigned)m.heap_size, (unsigned)m.heap_used);

    /* Never freed, never kept: the leak the pool exists to reclaim. */
    for (unsigned i = 0; i < LEAK_BLOCKS; i++) {
        volatile unsigned char *leak = malloc(LEAK_BLOCK);
        if (!leak) duneos_exit(CHILD_LEAK_REFUSED);
        leak[0] = (unsigned char)i;
    }
    if (!self_mem(&m) || m.heap_used < LEAK_BLOCKS * LEAK_BLOCK)
        duneos_exit(CHILD_NO_LEAK);

    volatile size_t big = 4u * (size_t)m.heap_size;
    void *b = malloc(big);
    dprintf(STDOUT_FILENO, "captured: malloc(%u) -> %p (want NULL)\n",
            (unsigned)big, b);
    if (b) {
        free(b);
        duneos_exit(CHILD_BIG_SERVED);
    }
    void *r = realloc(NULL, big);
    dprintf(STDOUT_FILENO, "captured: realloc(NULL, %u) -> %p (want NULL)\n",
            (unsigned)big, r);
    if (r) {
        free(r);
        duneos_exit(CHILD_REALLOC_NULL_SERVED);
    }

    if (mode == MODE_EXIT) duneos_exit(EXIT_LEFT);
}

static uint32_t internal_free(void)
{
    duneos_meminfo_t mi;
    return duneos_meminfo(&mi) == 0 ? mi.internal_free : 0;
}

/* One captured run of this file. Returns the child's exit code, or -1 when it
 * could not be run at all. */
static int run_child(char mode)
{
    if (write_mode(mode) != 0) return -1;
    void *app = NULL;
    int rc = -1;
    if (duneos_loader_load(SELF_PATH, &app) == 0) {
        char  *out = NULL;
        size_t len = 0;
        if (duneos_loader_run_captured(app, &out, &len) == 0) {
            rc = duneos_loader_get_captured_exit_code();
            if (out && len) write(STDOUT_FILENO, out, len);
        }
        free(out);
        duneos_loader_unload(app);
    }
    unlink(MODE_PATH);
    return rc;
}

static void check_run(char mode, int want)
{
    int rc = run_child(mode);
    dprintf(STDOUT_FILENO, "qemu_captured: run '%c' -> exit %d (want %d)\n",
            mode, rc, want);
    if (rc != want) {
        fail(mode == MODE_EXIT ? "the captured run that leaves through duneos_exit "
                                 "did not report the expected code"
                               : "the captured run that returns did not pass its checks");
    }
    duneos_proc_mem_t m;
    if (!self_mem(&m)) {
        fail("qemu_captured is missing from duneos_supervisor_list_mem()");
    } else if (m.heap_size != 0 || m.heap_used != 0) {
        dprintf(STDOUT_FILENO, "qemu_captured: after the run heap_size %u heap_used %u\n",
                (unsigned)m.heap_size, (unsigned)m.heap_used);
        fail("the host slot kept the captured pool after the run");
    }
}

static void host_main(void)
{
    emit_uart(MARKER_ENTERED);
    emit(BANNER_BEGIN);
    int fd = open("/dev/klog", O_RDONLY);
    if (fd >= 0) {
        /* Stack buffer on purpose: a static one lives in the app heap pool,
         * outside the slot bounds api_read validates against. */
        char    buf[256];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0)
            write(STDOUT_FILENO, buf, (size_t)n);
        close(fd);
    }
    emit(BANNER_END);

    duneos_proc_mem_t m;
    if (!self_mem(&m)) fail("qemu_captured is missing from duneos_supervisor_list_mem()");
    else if (m.heap_size != 0) fail("the host slot has a pool of its own");

    /* The first run absorbs one-time allocations (the capture file, loader
     * state), so the baseline below is a steady state. */
    check_run(MODE_RETURN, 0);

    uint32_t before = internal_free();
    for (unsigned i = 0; i < LEAK_RUNS; i++)
        check_run(i & 1u ? MODE_EXIT : MODE_RETURN, i & 1u ? EXIT_LEFT : 0);
    uint32_t after = internal_free();

    long drift = (long)before - (long)after;
    dprintf(STDOUT_FILENO, "qemu_captured: internal_free %u -> %u after %u leaking "
            "runs (leaked %u B per run)\n", (unsigned)before, (unsigned)after,
            LEAK_RUNS, (unsigned)(LEAK_BLOCKS * LEAK_BLOCK));
    if (before == 0 || after == 0) fail("duneos_meminfo failed");
    if (pool_expected() && (drift > (long)HEAP_DRIFT || drift < -(long)HEAP_DRIFT))
        fail("repeated leaking captured runs changed the kernel heap");

    /* A shell allocation outside any run is the kernel heap's own and stays so. */
    void *mine = malloc(64);
    if (!mine) fail("an allocation outside a captured run was refused");
    free(mine);

    if (s_failure) {
        dprintf(STDOUT_FILENO, "<<<DUNEOS-QEMU-CAPTURED FAILED: %s>>>\r\n", s_failure);
        emit_uart("<<<DUNEOS-QEMU-CAPTURED FAILED>>>\r\n");
        duneos_exit(1);
        return;
    }
    emit(MARKER_PASSED);
    emit_uart(MARKER_PASSED);
    duneos_exit(0);
}

void app_main(void)
{
    char mode = read_mode();
    if (mode == 0) host_main();
    else captured_body(mode);
}
