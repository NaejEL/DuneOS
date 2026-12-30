#pragma once

/* dmesg's pure half: the options and the text of one record, so the host suite runs the
 * shipped code (tests/host/test_dmesg_cli.c). Options and output are util-linux's. */

#include <stddef.h>
#include <stdint.h>

#define DMESG_USAGE "usage: dmesg [-rtwx] [-l LEVEL[,LEVEL...]]"

/* The longest line dmesg_format() makes, NUL included. */
#define DMESG_LINE_MAX 288

typedef struct {
    uint8_t levels;     /* bit n: print severity n (0 emerg .. 7 debug) */
    uint8_t raw;        /* -r */
    uint8_t notime;     /* -t */
    uint8_t follow;     /* -w */
    uint8_t decode;     /* -x */
} dmesg_opts_t;

/* 0, or -1 with one line for the user in msg. */
int dmesg_parse(int argc, char **argv, dmesg_opts_t *o, char *msg, size_t n);

/* One /dev/kmsg record "pri,seq,ts_us,-;text\n[ TAG=tag\n]" as the line to print, without its
 * end of line: its length, 0 when the options leave it out or it is no record. */
size_t dmesg_format(const dmesg_opts_t *o, const char *rec, size_t n, char *out, size_t outsz);
