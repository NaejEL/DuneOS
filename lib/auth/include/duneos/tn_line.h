#pragma once

/*
 * One line typed over a telnet connection (or a plain terminal), a byte at a time. Pure: the
 * caller reads and writes; this decides what a byte means. It drops the telnet option bytes
 * (IAC commands and subnegotiations), ends the line on CR LF, CR NUL or a lone CR or LF,
 * applies backspace, and refuses a line longer than its buffer instead of cutting it: a
 * password cut short would match a shorter password.
 */

#include <stddef.h>
#include <stdint.h>

typedef struct {
    char    *buf;
    size_t   cap;         /* bytes the line may hold, terminator excluded */
    size_t   n;
    uint8_t  st;
    uint8_t  after_cr;    /* the previous byte ended a line with CR: swallow one LF or NUL */
    uint8_t  too_long;
} tn_line_t;

typedef enum {
    TN_NONE = 0,      /* nothing to show */
    TN_CHAR,          /* a character was added: echo `*echo` if the line is visible */
    TN_ERASE,         /* the last character was removed: erase it on screen */
    TN_DONE,          /* the line is complete (buf is terminated); check too_long */
    TN_EOF,           /* Ctrl-D on an empty line */
    TN_INTR,          /* Ctrl-C: the line is abandoned */
} tn_act_t;

void     tn_line_init(tn_line_t *l, char *buf, size_t cap);
/* The next line into `buf`: the line's text and overflow flag start again, the telnet state does
 * not (the LF or NUL that follows a CR arrives after the line it ended, and belongs to no
 * prompt). */
void     tn_line_begin(tn_line_t *l, char *buf, size_t cap);
/* Feeds one byte. The character to echo, when the result is TN_CHAR, is stored in *echo. */
tn_act_t tn_line_feed(tn_line_t *l, uint8_t c, char *echo);
