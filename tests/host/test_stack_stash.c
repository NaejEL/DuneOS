/*
 * kernel/duneos_kernel/src/stack_stash.c — the stack a restarting service keeps
 * across its relaunch (SUP-03), compiled from the shipped source, driven against
 * a toy first-fit arena that charges an 8 B header and, for an aligned request,
 * size + align + header of contiguous room the way tlsf_memalign does.
 */

#include <stddef.h>
#include <stdint.h>

#include "duneos/stack_stash.h"
#include "tassert.h"

#define HDR        8u
#define MAXEXT     16
#define ARENA_SIZE 32520u
#define IMAGE_SIZE 12000u
#define STACK_SIZE 20480u
#define ALIGN      16u

typedef struct { size_t off, end; int used; } ext_t;
static ext_t g_ext[MAXEXT];

static size_t round_up(size_t v, size_t a) { return (v + a - 1) & ~(a - 1); }

static void arena_reset(void) { memset(g_ext, 0, sizeof g_ext); }

/* Returns the payload offset, or (size_t)-1 when the arena cannot serve it. */
static size_t arena_alloc(size_t size, size_t align)
{
    size_t g0 = 0;
    for (;;) {
        size_t g1 = ARENA_SIZE, next = ARENA_SIZE;
        for (int i = 0; i < MAXEXT; i++)
            if (g_ext[i].used && g_ext[i].off >= g0 && g_ext[i].off < g1) {
                g1 = g_ext[i].off;
                next = g_ext[i].end;
            }
        size_t start = round_up(g0 + HDR, align);
        size_t need  = align > 4 ? size + align + HDR : size + HDR;
        if (start + size <= g1 && g1 - g0 >= need) {
            for (int i = 0; i < MAXEXT; i++)
                if (!g_ext[i].used) {
                    g_ext[i] = (ext_t){ g0, start + size, 1 };
                    return start;
                }
            return (size_t)-1;
        }
        if (g1 == ARENA_SIZE) return (size_t)-1;
        g0 = next;
    }
}

static void arena_free(size_t payload)
{
    for (int i = 0; i < MAXEXT; i++)
        if (g_ext[i].used && g_ext[i].end > payload && g_ext[i].off < payload) {
            g_ext[i].used = 0;
            return;
        }
}

static void test_stash_roundtrip(void)
{
    duneos_stack_stash_t s = {0};
    int a, b;

    CHECK(duneos_stack_stash_take(&s, 64) == NULL);
    CHECK(duneos_stack_stash_drain(&s) == NULL);
    CHECK(duneos_stack_stash_put(&s, &a, 64) == NULL);
    CHECK(duneos_stack_stash_take(&s, 32) == NULL);
    CHECK(duneos_stack_stash_take(&s, 64) == &a);
    CHECK(duneos_stack_stash_take(&s, 64) == NULL);

    CHECK(duneos_stack_stash_put(&s, &a, 64) == NULL);
    CHECK(duneos_stack_stash_put(&s, &b, 128) == &a);
    CHECK(duneos_stack_stash_drain(&s) == &b);
    CHECK(duneos_stack_stash_drain(&s) == NULL);
    CHECK(duneos_stack_stash_take(&s, 128) == NULL);
}

static void test_put_null_keeps_nothing(void)
{
    duneos_stack_stash_t s = {0};
    int a;
    duneos_stack_stash_put(&s, &a, 64);
    CHECK(duneos_stack_stash_put(&s, NULL, 64) == &a);
    CHECK(duneos_stack_stash_take(&s, 64) == NULL);
}

static void test_unrelated_launch_cannot_take_the_kept_block(void)
{
    duneos_stack_stash_t restart = {0};
    duneos_stack_stash_t unrelated = {0};
    int a;

    duneos_stack_stash_put(&restart, &a, 64);
    CHECK(duneos_stack_stash_take(&unrelated, 64) == NULL);
    CHECK(duneos_stack_stash_take(&restart, 64) == &a);
}

/* Boot, then exit and relaunch 10 times. Between the free and the relaunch a
 * small kernel-side allocation lands at the bottom of the arena and shifts
 * everything above it by 8 B. */
static int run_restarts(int use_stash)
{
    duneos_stack_stash_t st = {0};
    int kept_in_arena = 0;

    arena_reset();
    size_t image = arena_alloc(IMAGE_SIZE, 4);
    size_t stack = arena_alloc(STACK_SIZE, ALIGN);
    CHECK(image != (size_t)-1);
    CHECK(stack != (size_t)-1);

    for (int n = 0; n < 10; n++) {
        arena_free(image);
        if (use_stash) {
            duneos_stack_stash_put(&st, (void *)(uintptr_t)(stack + 1), STACK_SIZE);
        } else {
            arena_free(stack);
        }
        size_t interloper = arena_alloc(1, 1);
        image = arena_alloc(IMAGE_SIZE, 4);

        if (use_stash) {
            void *p = duneos_stack_stash_take(&st, STACK_SIZE);
            stack = p ? (size_t)(uintptr_t)p - 1 : arena_alloc(STACK_SIZE, ALIGN);
        } else {
            stack = arena_alloc(STACK_SIZE, ALIGN);
        }
        if (stack != (size_t)-1) kept_in_arena++;
        if (interloper != (size_t)-1) arena_free(interloper);
        if (stack == (size_t)-1) {
            stack = 0;
            break;
        }
        if (image == (size_t)-1) image = 0;
    }
    CHECK(duneos_stack_stash_drain(&st) == NULL);
    return kept_in_arena;
}

static void test_stack_stays_in_the_arena_over_ten_restarts(void)
{
    CHECK_INT(run_restarts(1), 10);
}

static void test_without_the_stash_the_stack_leaves_the_arena(void)
{
    CHECK(run_restarts(0) < 10);
}

int main(void)
{
    test_stash_roundtrip();
    test_put_null_keeps_nothing();
    test_unrelated_launch_cannot_take_the_kept_block();
    test_stack_stays_in_the_arena_over_ten_restarts();
    test_without_the_stash_the_stack_leaves_the_arena();
    return t_report("test_stack_stash");
}
