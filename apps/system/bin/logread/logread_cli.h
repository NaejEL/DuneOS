#pragma once

/*
 * logread's pure half: its flags and the ordered list of log files, so the host suite runs
 * the shipped code (tests/host/test_logread_cli.c).
 *
 * `logread` is the userspace-log counterpart of `klog` (dmesg): it prints every `*.log` of
 * the log directory in name order, each line of a file being what the app logged.
 */

#include <stddef.h>

#define LOGREAD_EXIT_OK     0
#define LOGREAD_EXIT_FAIL   1
#define LOGREAD_EXIT_USAGE  1

#define LOGREAD_USAGE "usage: logread [-f]"

#define LOGREAD_MAX_FILES 16
#define LOGREAD_NAME_MAX  32

typedef struct {
    char   name[LOGREAD_MAX_FILES][LOGREAD_NAME_MAX];
    size_t count;
} logread_files_t;

/* Returns 0 (follow in *follow), or the offending flag character; an operand gives '-'. */
int logread_parse(int argc, char **argv, int *follow);

/* Adds `name` when it ends in ".log" (any case: FAT lists 8.3 names in capitals), keeping the list in name order. Returns 1 when added, 0 when it is not a log file, -1 when the list is full. */
int logread_add(logread_files_t *f, const char *name);

/* Where -f reads on from: `off` while the file is at least that long, 0 once it is shorter
 * (truncated, or rotated and recreated), so the new content is read from its start. */
long logread_resume_offset(long off, long size);
