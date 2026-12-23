#pragma once

/*
 * The running apps as /proc/<pid>/status shows them: ps and killall read the same files
 * a person reads with cat. proc_parse_status is the pure half, host-tested; proc_list_read
 * is the one that opens files.
 */

#define PROC_NAME_MAX 64

typedef struct {
    int  pid;
    char name[PROC_NAME_MAX];
    char state;            /* the letter of the State: line: S running, T stopped */
} proc_entry_t;

/* The text of one status file into `out`. Returns 0, or -1 when it has no Name: or Pid:
 * line. */
int proc_parse_status(const char *text, proc_entry_t *out);

/* Every pid directory of /proc, in directory order. Returns how many entries were filled
 * (at most `max`), or -1 when /proc cannot be opened. */
int proc_list_read(proc_entry_t *out, int max);
