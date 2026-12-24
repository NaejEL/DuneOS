#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The text a kernel abort leaves in the klog ring before the board resets (Xtensa
 * exception handler, supervisor.c). Pure, so tests/host/test_abort_report.c compiles
 * the shipped source; the handler allocates nothing and takes no lock.
 *
 * The report is DUNEOS_ABORT_LINES lines, each at most DUNEOS_ABORT_LINE_MAX bytes
 * with its NUL, and DUNEOS_ABORT_TOTAL_MAX in all: the handler runs on the faulting
 * task's stack with one line's buffer, and the ring is 7680 B.
 *
 *   0  "abort: <text>" for an assert or abort(), else
 *      "kernel exception cause=<n> pc=0x<..> vaddr=0x<..>"
 *   1  "task=<name> core=<n>"
 *   2  "bt: <pc> <pc> ..." at most DUNEOS_ABORT_FRAMES frames
 */
#define DUNEOS_ABORT_LINES      3
#define DUNEOS_ABORT_LINE_MAX   200
#define DUNEOS_ABORT_TOTAL_MAX  600
#define DUNEOS_ABORT_FRAMES     8
#define DUNEOS_ABORT_TEXT_MAX   120

typedef struct {
    uint32_t pc;
    uint32_t sp;
} duneos_abort_frame_t;

typedef struct {
    const char *text;       /* g_panic_abort_details; NULL when there is none, unterminated is fine */
    uint32_t    cause;
    uint32_t    pc;
    uint32_t    vaddr;
    const char *task;       /* NULL when unknown */
    int         core;
    uint32_t    sp;         /* the faulting frame's stack pointer */
    uint32_t    ram_lo;     /* a stack pointer outside [ram_lo, ram_hi) ends the backtrace */
    uint32_t    ram_hi;
} duneos_abort_info_t;

/* Advances `f` to the caller's frame; false when there is none. Called only with a
 * stack pointer inside RAM. */
typedef bool (*duneos_abort_walk_fn)(void *ctx, duneos_abort_frame_t *f);

/* Writes line `line` (0 to DUNEOS_ABORT_LINES - 1) into `out` of `cap` bytes, NUL
 * ended, and returns its length without the NUL; 0 for an unknown line or a `cap`
 * of 0. */
size_t duneos_abort_line(const duneos_abort_info_t *in, duneos_abort_walk_fn walk,
                         void *wctx, int line, char *out, size_t cap);
