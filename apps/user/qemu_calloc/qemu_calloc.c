/*
 * qemu_calloc — executable proof of SPEC-leg-04 and TLSF-01 on the `dbt qemu`
 * bench.
 *
 * `calloc` in an app resolves to libdune's wrapper, which calls
 * `__duneos_api_ptr->mem.calloc` = `duneos_supervisor_app_calloc` (api.c).
 * There is no host-testable seam: that function needs FreeRTOS, a live
 * supervisor slot and the ESP-IDF heap, so the emulator is the only place the
 * guard can actually be run rather than reviewed.
 *
 * The function serves an app from its slot's pool when the manifest declares
 * `heap_size >= 64`, and from the kernel heap otherwise. Since TLSF-01 the
 * pool serves every task of the app: app_main, and each pthread it creates,
 * which carries its owner's slot and generation. CHECK_BIG below turns that
 * into an observation: a request four times the pool is refused in app_main
 * AND in the thread. Before TLSF-01 the thread's lookup found no slot and the
 * same request was served by the kernel heap, never to be reclaimed.
 *
 * Past the overflow checks, the app proves the pool's ownership rules: that
 * realloc(NULL, n) is served by the pool, that a block may be freed by another
 * task of the app than the one that allocated it, and that three tasks
 * hammering the pool at once leave it at its baseline (`heap_used` from
 * duneos_supervisor_list_mem(), the figure `ps` prints).
 *
 * Like qemu_smoke, this app drains /dev/kmsg to its stdout: klog.c forwards
 * only level 'E' to ESP_LOG, so the boot lines the bench asserts on reach the
 * emulated UART no other way. Its own verdict goes to /dev/uart0 as well as
 * stdout, so it survives a supervisor-launched app's fd 1 pointing elsewhere.
 */

#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "duneos/libdune.h"

extern int dprintf(int fd, const char *fmt, ...);
extern int usleep(unsigned int usec);

#define BANNER_BEGIN   "<<<DUNEOS-QEMU-CALLOC klog begin>>>\r\n"
#define BANNER_END     "<<<DUNEOS-QEMU-CALLOC klog end>>>\r\n"
#define MARKER_ENTERED "<<<DUNEOS-QEMU-CALLOC app_main entered>>>\r\n"
#define MARKER_PASSED  "<<<DUNEOS-QEMU-CALLOC every check passed>>>\r\n"

/* Manifest heap_size. The slot pool is this big, so an allocation larger than
 * it cannot be served from it. */
#define SLOT_POOL_BYTES  4096u
#define CHECK_SMALL      512u
/* Four times the pool, so the pool must refuse it whichever task asks:
 * derived, not restated, so the two cannot drift apart. */
#define CHECK_BIG        (4u * SLOT_POOL_BYTES)
#define STRESS_CYCLES    1000u
#define STRESS_THREADS   2

static const char *s_failure;   /* first failed check, NULL while all pass */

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

/* Every request below goes through here so the operands reach calloc() as
 * runtime values. With literals, GCC constant-folds the product, warns about
 * it (-Walloc-size-larger-than=) and is entitled to reason about a call it has
 * already decided must fail — none of which tests the kernel. The volatile
 * locals are the whole point: an app asking for an absurd size at runtime is
 * exactly the case SPEC-leg-04 is about. */
static void *call_calloc(size_t n, size_t size)
{
    volatile size_t vn = n, vsize = size;
    return calloc(vn, vsize);
}

/* Returns 1 when every byte of `p[0..len)` is zero, 0 otherwise. */
static int all_zero(const unsigned char *p, size_t len)
{
    for (size_t i = 0; i < len; i++)
        if (p[i] != 0) return 0;
    return 1;
}

/* The checks every task of the app runs. `where` names the task in the
 * report. The last one is the pool probe: CHECK_BIG is four times the
 * declared pool, so only an allocator other than the pool could serve it. */
static void run_checks(const char *where)
{
    /* Criterion 1. A vector only earns its place if it answers differently on
     * a guarded and an unguarded kernel, which takes two properties at once:
     * the product must wrap, and it must wrap to a size the allocator on this
     * branch will actually serve. The two shapes SPEC-leg-04 names have the
     * first and not the second — SIZE_MAX/2 * 4 wraps to 0xFFFFFFFC (no heap
     * serves 4 GiB) and 0x10000 * 0x10000 wraps to exactly 0 (multi_heap_malloc
     * and heap_caps_* both refuse size 0) — so a bench built only on those two
     * passes on a broken kernel. Verified by removing the guard and re-running:
     * both stayed NULL.
     *
     * The vectors below wrap to 4, 8 and 512 bytes, all of which the 4 KiB slot
     * pool serves, so an unguarded kernel hands back a real block for a
     * multi-gigabyte request and is caught here. */
    void *ovf = call_calloc(0x40000001u, 4u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s overflow(0x40000001, 4) -> %p\n",
            where, ovf);
    if (ovf) {
        free(ovf);
        fail("calloc(0x40000001, 4) wrapped to a 4-byte block instead of "
             "returning NULL");
    }

    void *ovf2 = call_calloc(0x20000001u, 8u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s overflow(0x20000001, 8) -> %p\n",
            where, ovf2);
    if (ovf2) {
        free(ovf2);
        fail("calloc(0x20000001, 8) wrapped to an 8-byte block instead of "
             "returning NULL");
    }

    /* Mid-magnitude, and the reason this block exists. Every vector above has
     * one huge operand, so a kernel that merely rejects large operands —
     * `if (n > 0x10000000 || size > 0x10000000) return NULL;`, a guard written
     * from the shape of the bug rather than from the product — passes all of
     * them while still serving 512 bytes for an 8 GiB request. Here both
     * operands are ordinary (0x1000001 and 0x200, either of which a real app
     * could legitimately pass) and only the product, 0x2_0000_0200, wraps.
     * Nothing but an actual product check answers NULL to this.
     *
     * The wrapped size is 512 and not the more obvious 4096: the slot pool is
     * 4096 bytes total, so a 4096-byte request is refused by the pool itself
     * on the branch that matters and the vector would prove nothing there. */
    void *ovf_mid = call_calloc(0x1000001u, 0x200u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s overflow(0x1000001, 0x200) -> %p\n",
            where, ovf_mid);
    if (ovf_mid) {
        free(ovf_mid);
        fail("calloc(0x1000001, 0x200) wrapped to a 512-byte block instead of "
             "returning NULL");
    }

    /* Same product with the operands swapped, and one more vector whose *large*
     * operand is `size`. The guard is symmetric in n and size; the vector set
     * was not, and a guard that checked only `n` — or only the first argument
     * of a hand-written comparison — would have passed everything above. */
    void *ovf_mid_swapped = call_calloc(0x200u, 0x1000001u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s overflow(0x200, 0x1000001) -> %p\n",
            where, ovf_mid_swapped);
    if (ovf_mid_swapped) {
        free(ovf_mid_swapped);
        fail("calloc(0x200, 0x1000001) wrapped to a 512-byte block instead of "
             "returning NULL");
    }

    void *ovf_big_size = call_calloc(4u, 0x40000001u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s overflow(4, 0x40000001) -> %p\n",
            where, ovf_big_size);
    if (ovf_big_size) {
        free(ovf_big_size);
        fail("calloc(4, 0x40000001) wrapped to a 4-byte block instead of "
             "returning NULL");
    }

    /* The two shapes named in the spec. They cannot fail an unguarded build,
     * but they pin that the guard does not change what those calls answer. */
    void *ovf3 = call_calloc(SIZE_MAX / 2u, 4u);
    void *ovf4 = call_calloc(0x10000u, 0x10000u);
    dprintf(STDOUT_FILENO,
            "qemu_calloc: %s overflow(SIZE_MAX/2, 4) -> %p  "
            "overflow(0x10000, 0x10000) -> %p\n", where, ovf3, ovf4);
    if (ovf3) { free(ovf3); fail("calloc(SIZE_MAX/2, 4) did not return NULL"); }
    if (ovf4) { free(ovf4); fail("calloc(0x10000, 0x10000) did not return NULL"); }

    /* Criterion 2 — zero product. Both allocators under the function bail out
     * on a zero size, so NULL is the behaviour that was there before the guard
     * and the behaviour the guard must not change. */
    void *z1 = call_calloc(0u, 4u);
    void *z2 = call_calloc(4u, 0u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s zero(0,4) -> %p  zero(4,0) -> %p\n",
            where, z1, z2);
    if (z1) { free(z1); fail("calloc(0, 4) stopped returning NULL"); }
    if (z2) { free(z2); fail("calloc(4, 0) stopped returning NULL"); }

    /* Criterion 3, and the risk the spec names: the guard must not break the
     * ordinary path. Dirty the block, free it, ask for the same size again —
     * the allocator hands back the same region, so a zeroed result proves the
     * memset ran rather than proving the heap happened to be clean. */
    unsigned char *dirty = call_calloc(CHECK_SMALL, 1u);
    if (!dirty) {
        fail("a normal calloc() of CHECK_SMALL bytes returned NULL");
        return;
    }
    memset(dirty, 0xAA, CHECK_SMALL);
    free(dirty);

    unsigned char *p = call_calloc(CHECK_SMALL / 4u, 4u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s normal(%u, 4) -> %p\n",
            where, (unsigned)(CHECK_SMALL / 4u), (void *)p);
    if (!p) {
        fail("a normal calloc() returned NULL after the overflow calls");
        return;
    }
    if (!all_zero(p, CHECK_SMALL))
        fail("a normal calloc() block was not zero over its whole length");
    free(p);

    unsigned char *big = call_calloc(CHECK_BIG, 1u);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s probe(%u) -> %p (want NULL)\n",
            where, (unsigned)CHECK_BIG, (void *)big);
    if (big) {
        free(big);
        fail("the over-pool calloc probe was served, so this call did not go "
             "to the app's pool");
    }

    /* TLSF-01: realloc(NULL, n) is malloc(n), and must come from the same
     * pool. Before the fix it skipped the pool and the kernel heap served it. */
    volatile size_t vbig = CHECK_BIG;
    void *r = realloc(NULL, vbig);
    dprintf(STDOUT_FILENO, "qemu_calloc: %s realloc(NULL, %u) -> %p (want NULL)\n",
            where, (unsigned)CHECK_BIG, r);
    if (r) {
        free(r);
        fail("realloc(NULL, over-pool) was served, so it did not go to the "
             "app's pool");
    }
}

/* -1 when the app is not listed. */
static long pool_used(void)
{
    duneos_proc_mem_t p[8];
    int n = duneos_supervisor_list_mem(p, 8);
    for (int i = 0; i < n; i++)
        if (strcmp(p[i].name, "qemu_calloc") == 0) return (long)p[i].heap_used;
    return -1;
}

static void *thread_checks(void *arg)
{
    (void)arg;
    run_checks("thread");
    return NULL;
}

/* Freed by the other task: the child frees what app_main allocated, and hands
 * back one of its own for app_main to free. */
static void *cross_free(void *arg)
{
    free(arg);
    void *mine = malloc(96);
    if (mine) memset(mine, 0x5A, 96);
    return mine;
}

static unsigned rnd(unsigned *s)
{
    *s = *s * 1103515245u + 12345u;
    return *s >> 16;
}

/* Two live blocks per task at a time, mixed sizes, each stamped with its
 * owner's byte and checked before it is freed: a pool corrupted by an
 * unserialised concurrent free or malloc shows up as a wrong stamp, a NULL
 * from a pool that is nowhere near full, or a CORRUPT HEAP abort. */
/* Each task bumps its own counter every cycle and counts the cycles in which
 * another task's counter moved: a run with no such cycle never overlapped,
 * and would prove nothing about the lock. */
static volatile unsigned s_progress[STRESS_THREADS + 1];
static volatile unsigned s_overlaps[STRESS_THREADS + 1];

static const char *stress(unsigned id, unsigned seed, unsigned char stamp)
{
    unsigned char *held[2] = { NULL, NULL };
    size_t         len[2]  = { 0, 0 };
    unsigned       seen[STRESS_THREADS + 1] = { 0 };
    for (unsigned i = 0; i < STRESS_CYCLES; i++) {
        unsigned k = i & 1u;
        s_progress[id] = i + 1u;
        for (unsigned t = 0; t <= STRESS_THREADS; t++) {
            unsigned now = s_progress[t];
            if (t != id && now != seen[t] && now != 0u && now != STRESS_CYCLES) {
                s_overlaps[id]++;
            }
            seen[t] = now;
        }
        /* The threads run at pthread priority 5, above the app task's 2, and a
         * thousand small cycles fit inside one tick: left alone, each task runs
         * its whole loop before the next starts. A one-tick sleep every 50
         * cycles hands the pool over mid-run, blocks held. */
        if (i % 50u == 49u) usleep(1000);
        if (held[k]) {
            for (size_t j = 0; j < len[k]; j++)
                if (held[k][j] != stamp) return "a pool block changed under its owner";
            free(held[k]);
        }
        len[k]  = 8u + rnd(&seed) % 200u;
        held[k] = malloc(len[k]);
        if (!held[k]) return "the pool refused a small block during the stress run";
        memset(held[k], stamp, len[k]);
    }
    free(held[0]);
    free(held[1]);
    return NULL;
}

static void *stress_thread(void *arg)
{
    uintptr_t id = (uintptr_t)arg;
    return (void *)stress((unsigned)id, 0x1234u + (unsigned)id, (unsigned char)(0xA0u + id));
}

static void run_pool_checks(long baseline)
{
    void *from_main = malloc(64);
    if (!from_main) {
        fail("app_main could not allocate the cross-free block");
        return;
    }
    pthread_t t;
    void *from_child = NULL;
    if (pthread_create(&t, NULL, cross_free, from_main) != 0) {
        free(from_main);
        fail("could not start the cross-free thread");
        return;
    }
    pthread_join(t, &from_child);
    if (!from_child) fail("the cross-free thread's own malloc returned NULL");
    free(from_child);
    long after_cross = pool_used();
    dprintf(STDOUT_FILENO, "qemu_calloc: cross-free heap_used %ld (baseline %ld)\n",
            after_cross, baseline);
    if (after_cross != baseline)
        fail("a block freed by another task of the app did not return to the pool");

    /* realloc(p, 0) frees p; heap_used must come back down with it. */
    void *gone = malloc(48);
    void *r0 = gone ? realloc(gone, 0) : NULL;
    long after_r0 = pool_used();
    dprintf(STDOUT_FILENO, "qemu_calloc: realloc(p, 0) -> %p, heap_used %ld "
            "(baseline %ld)\n", r0, after_r0, baseline);
    if (!gone) fail("app_main could not allocate the realloc(p, 0) block");
    if (r0) fail("realloc(p, 0) returned a block");
    if (after_r0 != baseline)
        fail("realloc(p, 0) did not return its block to the pool");

    pthread_t st[STRESS_THREADS];
    int started = 0;
    for (int i = 0; i < STRESS_THREADS; i++) {
        if (pthread_create(&st[i], NULL, stress_thread, (void *)(uintptr_t)(i + 1)) != 0) {
            fail("could not start a stress thread");
            break;
        }
        started++;
    }
    const char *err = stress(0, 0x99u, 0xA0u);
    if (err) fail(err);
    for (int i = 0; i < started; i++) {
        void *terr = NULL;
        pthread_join(st[i], &terr);
        if (terr) fail((const char *)terr);
    }
    long after_stress = pool_used();
    unsigned overlaps = 0;
    for (int i = 0; i <= STRESS_THREADS; i++) overlaps += s_overlaps[i];
    dprintf(STDOUT_FILENO, "qemu_calloc: stress %d tasks x %u cycles, %u overlapping "
            "cycles, heap_used %ld (baseline %ld)\n", started + 1, STRESS_CYCLES,
            overlaps, after_stress, baseline);
    if (overlaps == 0)
        fail("the stress tasks never ran at the same time, so the pool lock is unproven");
    if (after_stress != baseline)
        fail("the pool did not return to its baseline after the stress run");
}

void app_main(void)
{
    emit_uart(MARKER_ENTERED);
    emit(BANNER_BEGIN);

    int fd = open("/dev/kmsg", O_RDONLY | O_NONBLOCK);
    if (fd >= 0) {
        /* Stack buffer on purpose: a static one lives in the app heap pool,
         * outside the slot bounds api_read validates against. One record per
         * read(), refused when it does not fit. */
        char    buf[512];
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0)
            write(STDOUT_FILENO, buf, (size_t)n);
        close(fd);
    }
    emit(BANNER_END);

    long baseline = pool_used();
    if (baseline < 0) fail("qemu_calloc is missing from duneos_supervisor_list_mem()");

    run_checks("app_main");

    pthread_t t;
    int rc = pthread_create(&t, NULL, thread_checks, NULL);
    if (rc != 0) {
        dprintf(STDOUT_FILENO, "qemu_calloc: pthread_create rc=%d\n", rc);
        fail("could not start the thread checks (pthread_create failed)");
    } else {
        pthread_join(t, NULL);
    }

    run_pool_checks(baseline);

    if (s_failure) {
        dprintf(STDOUT_FILENO,
                "<<<DUNEOS-QEMU-CALLOC FAILED: %s>>>\r\n", s_failure);
        emit_uart("<<<DUNEOS-QEMU-CALLOC FAILED>>>\r\n");
        duneos_exit(1);
        return;
    }

    emit(MARKER_PASSED);
    emit_uart(MARKER_PASSED);
    duneos_exit(0);
}
