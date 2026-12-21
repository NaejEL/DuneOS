#pragma once

/*
 * lwIP's counters as a published file, for the calibration build only: the kernel
 * writes AMBIENT_LWIPSTATS_PATH in the probe build and nothing otherwise,
 * so a shipped image has neither the file nor this unit. The file is text (read it
 * with `cat`), fixed in size and rewritten in place: with WiFi up, tmpfs keeps only
 * a file's first chunk across O_TRUNC (ADR 034 addendum), so it is made at full size
 * before the first network step.
 */

#include <stddef.h>

#include "duneos/hal_lwip.h"

#define LWIPSTATS_FILE_SIZE 1536u

/* Writes the text of s into out (cap bytes) padded with spaces to exactly cap - 1
 * bytes and a final newline. Rows: `memp <name> used max err` per pool, `pbuf
 * <name> ...` for the pbuf pools, `mem heap avail used max err`. Returns the length
 * of the content before the padding; cap is the file size and must be at least 64. */
size_t lwipstats_format(char *out, size_t cap, const hal_lwip_stats_t *s);

/* Create the file at full size. 0 or -errno. */
int lwipstats_create(void);

/* Rewrite it in place from the stack's current counters. */
void lwipstats_publish(void);
