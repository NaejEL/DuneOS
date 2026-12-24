/*
 * kernel/duneos_kernel/src/abort_report.c — the text a kernel abort leaves in the
 * klog ring, from the shipped source.
 */

#include <string.h>

#include "duneos/abort_report.h"
#include "tassert.h"

#define RAM_LO 0x3fc88000u
#define RAM_HI 0x3fcf0000u

typedef struct {
    int      calls;
    uint32_t seen_sp[16];
} walker_t;

static bool walk(void *ctx, duneos_abort_frame_t *f)
{
    walker_t *w = ctx;
    if (w->calls < 16) w->seen_sp[w->calls] = f->sp;
    w->calls++;
    f->pc = 0x40370000u + (uint32_t)w->calls * 0x10u;
    f->sp += 0x20u;
    return true;
}

static bool walk_into_ram_end(void *ctx, duneos_abort_frame_t *f)
{
    (void)ctx;
    f->pc = 0x40380000u;
    f->sp = RAM_HI + 0x100u;
    return true;
}

static duneos_abort_info_t info(const char *text)
{
    duneos_abort_info_t in = {
        .text = text, .cause = 0, .pc = 0x4037ec3cu, .vaddr = 0x0u,
        .task = "tiT", .core = 1, .sp = RAM_LO + 0x4000u,
        .ram_lo = RAM_LO, .ram_hi = RAM_HI,
    };
    return in;
}

static size_t render(const duneos_abort_info_t *in, duneos_abort_walk_fn fn, void *ctx,
                     char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX])
{
    size_t total = 0;
    for (int i = 0; i < DUNEOS_ABORT_LINES; i++) {
        size_t n = duneos_abort_line(in, fn, ctx, i, lines[i], DUNEOS_ABORT_LINE_MAX);
        CHECK(n < DUNEOS_ABORT_LINE_MAX);
        CHECK_INT(strlen(lines[i]), n);
        total += n + 1;
    }
    return total;
}

static void test_the_abort_text_the_task_the_core_and_a_backtrace(void)
{
    duneos_abort_info_t in = info("assert failed: sys_sem_signal queue.c:936 (pxQueue)");
    walker_t w = { 0 };
    char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX];
    size_t total = render(&in, walk, &w, lines);

    CHECK_STR(lines[0], "abort: assert failed: sys_sem_signal queue.c:936 (pxQueue)");
    CHECK_STR(lines[1], "task=tiT core=1");
    CHECK(strncmp(lines[2], "bt: 0x4037ec3c 0x40370010 ", 26) == 0);
    CHECK(total <= DUNEOS_ABORT_TOTAL_MAX);
    CHECK_INT(w.calls, DUNEOS_ABORT_FRAMES - 1);
    CHECK_INT(w.seen_sp[0], RAM_LO + 0x4000u);
}

static void test_a_null_text_gives_the_cause_pc_and_vaddr(void)
{
    duneos_abort_info_t in = info(NULL);
    in.cause = 28;
    in.vaddr = 0x10u;
    char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX];
    render(&in, NULL, NULL, lines);
    CHECK_STR(lines[0], "kernel exception cause=28 pc=0x4037ec3c vaddr=0x00000010");
    CHECK_STR(lines[2], "bt: 0x4037ec3c");
}

static void test_a_text_with_no_end_is_cut_and_never_overruns(void)
{
    char text[200];
    memset(text, 'A', sizeof(text));
    duneos_abort_info_t in = info(text);
    char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX];
    size_t total = render(&in, walk, &(walker_t){ 0 }, lines);
    CHECK(strlen(lines[0]) < DUNEOS_ABORT_LINE_MAX);
    CHECK(strcmp(lines[0] + strlen(lines[0]) - 3, "...") == 0);
    CHECK_INT(strlen(lines[0]), strlen("abort: ") + DUNEOS_ABORT_TEXT_MAX + 3);
    CHECK(total <= DUNEOS_ABORT_TOTAL_MAX);
}

static void test_a_control_character_in_the_text_does_not_reach_the_ring(void)
{
    duneos_abort_info_t in = info("a\nb\x01");
    char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX];
    render(&in, NULL, NULL, lines);
    CHECK_STR(lines[0], "abort: a?b?");
}

static void test_a_stack_pointer_outside_ram_ends_the_backtrace(void)
{
    duneos_abort_info_t in = info("x");
    char lines[DUNEOS_ABORT_LINES][DUNEOS_ABORT_LINE_MAX];

    in.sp = 0x20u;
    walker_t w = { 0 };
    render(&in, walk, &w, lines);
    CHECK_STR(lines[2], "bt: 0x4037ec3c");
    CHECK_INT(w.calls, 0);

    in.sp = RAM_LO + 0x4000u;
    render(&in, walk_into_ram_end, NULL, lines);
    CHECK_STR(lines[2], "bt: 0x4037ec3c 0x40380000");

    in.sp = RAM_LO + 0x4001u;
    render(&in, walk, &w, lines);
    CHECK_STR(lines[2], "bt: 0x4037ec3c");
}

static void test_a_line_buffer_too_small_is_still_ended_and_an_unknown_line_is_empty(void)
{
    duneos_abort_info_t in = info("abcdefghij");
    char small[8];
    CHECK_INT(duneos_abort_line(&in, NULL, NULL, 0, small, sizeof(small)), 7);
    CHECK_STR(small, "abort: ");
    CHECK_INT(duneos_abort_line(&in, NULL, NULL, 0, small, 0), 0);
    CHECK_INT(duneos_abort_line(&in, NULL, NULL, 3, small, sizeof(small)), 0);
}

int main(void)
{
    test_the_abort_text_the_task_the_core_and_a_backtrace();
    test_a_null_text_gives_the_cause_pc_and_vaddr();
    test_a_text_with_no_end_is_cut_and_never_overruns();
    test_a_control_character_in_the_text_does_not_reach_the_ring();
    test_a_stack_pointer_outside_ram_ends_the_backtrace();
    test_a_line_buffer_too_small_is_still_ended_and_an_unknown_line_is_empty();
    return t_report("abort_report");
}
