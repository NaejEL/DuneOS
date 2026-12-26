#include "duneos/n_tty.h"

void n_tty_init(n_tty_t *q)
{
    q->head = 0;
    q->len  = 0;
}

size_t n_tty_len(const n_tty_t *q)
{
    return q->len;
}

size_t n_tty_room(const n_tty_t *q)
{
    return N_TTY_QSIZE - q->len;
}

void n_tty_flush(n_tty_t *q)
{
    q->head = 0;
    q->len  = 0;
}

static void put(n_tty_t *q, uint8_t c)
{
    q->q[(q->head + q->len) % N_TTY_QSIZE] = c;
    q->len++;
}

unsigned n_tty_feed(n_tty_t *q, const struct termios *t, bool signals,
                    const uint8_t *in, size_t n, size_t *used)
{
    const bool   isig = signals && (t->c_lflag & ISIG) && t->c_cc[VINTR] != 0;
    const uint8_t intr = t->c_cc[VINTR];
    unsigned     flags = 0;
    size_t       i;

    for (i = 0; i < n; i++) {
        uint8_t c = in[i];
        if (isig && c == intr) {
            flags |= N_TTY_INTR;
            if (!(t->c_lflag & NOFLSH)) n_tty_flush(q);
            continue;
        }
        if (q->len >= N_TTY_QSIZE) {
            if (isig) continue;
            break;
        }
        if ((t->c_iflag & ICRNL) && c == '\r') c = '\n';
        put(q, c);
    }
    *used = i;
    return flags;
}

size_t n_tty_read(n_tty_t *q, uint8_t *out, size_t n)
{
    size_t k = n < q->len ? n : q->len;
    for (size_t i = 0; i < k; i++) out[i] = q->q[(q->head + i) % N_TTY_QSIZE];
    q->head = (uint16_t)((q->head + k) % N_TTY_QSIZE);
    q->len  = (uint16_t)(q->len - k);
    return k;
}
