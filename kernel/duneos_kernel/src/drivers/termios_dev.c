#include "termios_dev.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#define DEFAULT_VMIN   0
#define DEFAULT_VTIME  1

static int rate_of(speed_t code, speed_t explicit_rate, uint32_t *rate)
{
    uint32_t r = (code == BOTHER) ? explicit_rate : duneos_termios_code_rate(code);
    if (r == 0) return -EINVAL;
    *rate = r;
    return 0;
}

int duneos_termios_to_line(const struct termios *t, duneos_hal_uart_line_t *line)
{
    if (t->c_cflag & CMSPAR) return -EINVAL;

    uint32_t out;
    int rc = rate_of(t->c_cflag & CBAUD, t->c_ospeed, &out);
    if (rc != 0) return rc;

    speed_t in_code = (t->c_cflag & CIBAUD) >> IBSHIFT;
    if (in_code != 0) {
        uint32_t in;
        if ((rc = rate_of(in_code, t->c_ispeed, &in)) != 0) return rc;
        if (in != out) return -EINVAL;
    }

    switch (t->c_cflag & CSIZE) {
    case CS5: line->data_bits = 5; break;
    case CS6: line->data_bits = 6; break;
    case CS7: line->data_bits = 7; break;
    default:  line->data_bits = 8; break;
    }

    if (!(t->c_cflag & PARENB))      line->parity = DUNEOS_HAL_UART_PARITY_NONE;
    else if (t->c_cflag & PARODD)    line->parity = DUNEOS_HAL_UART_PARITY_ODD;
    else                             line->parity = DUNEOS_HAL_UART_PARITY_EVEN;

    line->baud_rate = out;
    line->stop_bits = (t->c_cflag & CSTOPB) ? 2 : 1;
    line->rts_cts   = (t->c_cflag & CRTSCTS) != 0;
    return 0;
}

void duneos_termios_from_line(const duneos_hal_uart_line_t *line, struct termios *t)
{
    memset(t, 0, sizeof(*t));

    tcflag_t c = CREAD | CLOCAL;
    switch (line->data_bits) {
    case 5:  c |= CS5; break;
    case 6:  c |= CS6; break;
    case 7:  c |= CS7; break;
    default: c |= CS8; break;
    }
    if (line->parity != DUNEOS_HAL_UART_PARITY_NONE) c |= PARENB;
    if (line->parity == DUNEOS_HAL_UART_PARITY_ODD)  c |= PARODD;
    if (line->stop_bits == 2)                        c |= CSTOPB;
    if (line->rts_cts)                               c |= CRTSCTS;
    c |= duneos_termios_rate_code(line->baud_rate);

    t->c_cflag        = c;
    t->c_ispeed       = line->baud_rate;
    t->c_ospeed       = line->baud_rate;
    t->c_cc[VMIN]     = DEFAULT_VMIN;
    t->c_cc[VTIME]    = DEFAULT_VTIME;
}

static int run(int (*fn)(void *), void *ctx)
{
    return fn ? fn(ctx) : 0;
}

static int set_attr(struct termios *state, const duneos_termios_ops_t *ops,
                    void *ctx, int cmd, const struct termios *in)
{
    duneos_hal_uart_line_t line;
    int rc = duneos_termios_to_line(in, &line);
    if (rc != 0) return rc;

    if (cmd == TCSETSW || cmd == TCSETSF) {
        if ((rc = run(ops->drain, ctx)) != 0) return rc;
    }
    if (cmd == TCSETSF) {
        if ((rc = run(ops->flush_rx, ctx)) != 0) return rc;
    }
    if (ops->apply && (rc = ops->apply(ctx, &line)) != 0) return rc;

    *state = *in;
    state->c_ospeed = line.baud_rate;
    state->c_ispeed = line.baud_rate;
    return 0;
}

int duneos_termios_ioctl(struct termios *state, const duneos_termios_ops_t *ops,
                         void *ctx, int cmd, void *arg)
{
    switch (cmd) {
    case TCGETS:
        if (ops->arg_writable && !ops->arg_writable(arg, sizeof(*state))) return -EFAULT;
        memcpy(arg, state, sizeof(*state));
        return 0;

    case TCSETS:
    case TCSETSW:
    case TCSETSF: {
        if (ops->arg_readable && !ops->arg_readable(arg, sizeof(*state))) return -EFAULT;
        struct termios in;
        memcpy(&in, arg, sizeof(in));
        return set_attr(state, ops, ctx, cmd, &in);
    }

    case TCFLSH: {
        intptr_t queue = (intptr_t)arg;
        if (queue != TCIFLUSH && queue != TCOFLUSH && queue != TCIOFLUSH) return -EINVAL;
        if (queue == TCOFLUSH) return 0;
        return run(ops->flush_rx, ctx);
    }

    case TCSBRK:
        /* A break needs the TX pin under software control, which no port gives. */
        if ((intptr_t)arg == 0) return -EINVAL;
        return run(ops->drain, ctx);

    default:
        return -ENOTTY;
    }
}
