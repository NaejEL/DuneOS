#include "duneos/tn_line.h"

enum { S_TEXT = 0, S_IAC, S_VERB, S_SB, S_SB_IAC };

#define IAC 255
#define SB  250
#define SE  240

void tn_line_init(tn_line_t *l, char *buf, size_t cap)
{
    l->st       = S_TEXT;
    l->after_cr = 0;
    tn_line_begin(l, buf, cap);
}

void tn_line_begin(tn_line_t *l, char *buf, size_t cap)
{
    l->buf      = buf;
    l->cap      = cap;
    l->n        = 0;
    l->too_long = 0;
    if (cap) buf[0] = '\0';
}

tn_act_t tn_line_feed(tn_line_t *l, uint8_t c, char *echo)
{
    switch (l->st) {
    case S_IAC:
        if (c >= 251 && c <= 254) l->st = S_VERB;
        else if (c == SB)         l->st = S_SB;
        else                      l->st = S_TEXT;
        return TN_NONE;
    case S_VERB:
        l->st = S_TEXT;
        return TN_NONE;
    case S_SB:
        if (c == IAC) l->st = S_SB_IAC;
        return TN_NONE;
    case S_SB_IAC:
        l->st = c == SE ? S_TEXT : S_SB;
        return TN_NONE;
    default:
        break;
    }

    if (c == IAC) {
        l->st = S_IAC;
        return TN_NONE;
    }
    if (l->after_cr) {
        l->after_cr = 0;
        if (c == '\n' || c == 0) return TN_NONE;
    }
    if (c == '\r' || c == '\n') {
        l->after_cr = c == '\r';
        l->buf[l->n] = '\0';
        return TN_DONE;
    }
    if (c == 8 || c == 127) {
        if (l->too_long) return TN_NONE;
        if (l->n == 0) return TN_NONE;
        l->n--;
        l->buf[l->n] = '\0';
        return TN_ERASE;
    }
    if (c == 3) return TN_INTR;
    if (c == 4) return l->n == 0 ? TN_EOF : TN_NONE;
    if (c < 32) return TN_NONE;
    if (l->n >= l->cap) {
        l->too_long = 1;
        return TN_NONE;
    }
    l->buf[l->n++] = (char)c;
    l->buf[l->n]   = '\0';
    if (echo) *echo = (char)c;
    return TN_CHAR;
}
