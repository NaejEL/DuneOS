#pragma once

#include <stddef.h>
#include <stdint.h>

/*
 * The line assembler of a background app's stdout: its writes become one klog record per line.
 * A write may carry part of a line or several; CR and LF end a line and are dropped, an empty
 * line makes no record, and a line past DUNEOS_LOGLINE_MAX is cut and marked. Pure, so
 * tests/host/test_app_logline.c compiles the shipped source.
 */

#define DUNEOS_LOGLINE_MAX 120

typedef struct {
    uint8_t len;
    uint8_t cut;
    char    buf[DUNEOS_LOGLINE_MAX + 4];   /* the line, the "..." mark and the NUL */
} duneos_logline_t;

typedef void (*duneos_logline_emit_fn)(void *ctx, const char *line);

void duneos_logline_init(duneos_logline_t *l);
void duneos_logline_push(duneos_logline_t *l, const char *data, size_t len,
                         duneos_logline_emit_fn emit, void *ctx);
/* The app has ended: a partial line is one more record. */
void duneos_logline_flush(duneos_logline_t *l, duneos_logline_emit_fn emit, void *ctx);

/* The fd a write by an app's own task lands on: stderr of an app launched with no parent to read
 * it (no child record) goes where its stdout goes, so both reach klog. Anything else is unchanged. */
int duneos_logline_write_fd(int fd, int has_slot, int has_child);
