#pragma once

/*
 * ls's pure half: its flags and the text of one entry, so the host suite runs the shipped
 * code (tests/host/test_ls_fmt.c).
 *
 * There is no owner, group, link count or permission model: `-l` prints `root root` and a
 * link count of 1, and the mode from the entry's kind alone, with the Linux column layout.
 */

#include <stddef.h>
#include <stdint.h>

#define LS_EXIT_OK     0
#define LS_EXIT_FAIL   1
#define LS_EXIT_USAGE  1

#define LS_USAGE "usage: ls [-1alhpF] [PATH...]"

typedef struct {
    int all, lng, human, slash, classify;
} ls_opts_t;

/* Parses the flags of argv[1..]; `*first` is the index of the first operand. 0, or the
 * character of the unknown flag. */
int ls_parse(int argc, char **argv, ls_opts_t *o, int *first);

/* Whether printing an entry of type `d_type` (a DT_* value from readdir) needs a stat: its
 * size and date for -l, its mode for -F on a regular file (a FAT file reports every mode
 * as executable), and its kind when readdir gave none. */
int ls_needs_stat(const ls_opts_t *o, int d_type);

/* The line for one entry, without the newline. `size` is in bytes, `mtime` in seconds
 * since 1970 (0 when unknown). */
void ls_format(const ls_opts_t *o, const char *name, int is_dir, int is_exec, uint64_t size,
               int64_t mtime, char *out, size_t cap);
