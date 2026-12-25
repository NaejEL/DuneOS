#include "stty_cli.h"

#include <stdio.h>
#include <string.h>

typedef struct { speed_t code; uint32_t rate; } speed_row_t;

static const speed_row_t k_speeds[] = {
    { B50, 50 }, { B75, 75 }, { B110, 110 }, { B134, 134 }, { B150, 150 }, { B200, 200 },
    { B300, 300 }, { B600, 600 }, { B1200, 1200 }, { B1800, 1800 }, { B2400, 2400 },
    { B4800, 4800 }, { B9600, 9600 }, { B19200, 19200 }, { B38400, 38400 },
    { B57600, 57600 }, { B115200, 115200 }, { B230400, 230400 }, { B460800, 460800 },
    { B500000, 500000 }, { B576000, 576000 }, { B921600, 921600 },
    { B1000000, 1000000 }, { B1152000, 1152000 }, { B1500000, 1500000 },
    { B2000000, 2000000 }, { B2500000, 2500000 }, { B3000000, 3000000 },
};

#define RATE_MAX 5000000u   /* the ESP32 UART's ceiling */

static void say(char *err, size_t n, const char *fmt, const char *arg)
{
    snprintf(err, n, fmt, arg);
}

int stty_parse(int argc, char **argv, stty_cmd_t *c, char *err, size_t errn)
{
    memset(c, 0, sizeof(*c));
    c->op = STTY_SHOW;
    int have_op = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-F") == 0) {
            if (i + 1 >= argc) { say(err, errn, "option requires an argument -- '%s'", "F"); return -1; }
            c->device = argv[++i];
            continue;
        }
        stty_op_t op;
        uint32_t speed = 0;
        if (strcmp(a, "-a") == 0) op = STTY_ALL;
        else if (strcmp(a, "raw") == 0) op = STTY_RAW;
        else if (strcmp(a, "sane") == 0) op = STTY_SANE;
        else if (a[0] >= '0' && a[0] <= '9') {
            uint64_t v = 0;
            for (const char *p = a; *p; p++) {
                if (*p < '0' || *p > '9') { say(err, errn, "invalid integer argument '%s'", a); return -1; }
                v = v * 10 + (uint64_t)(*p - '0');
                if (v > RATE_MAX) { say(err, errn, "invalid speed '%s'", a); return -1; }
            }
            if (v == 0) { say(err, errn, "invalid speed '%s'", a); return -1; }
            op = STTY_SPEED;
            speed = (uint32_t)v;
        } else if (a[0] == '-') {
            say(err, errn, "invalid option -- '%s'", a + 1);
            return -1;
        } else {
            say(err, errn, "invalid argument '%s'", a);
            return -1;
        }
        if (have_op) { say(err, errn, "only one setting at a time: '%s'", a); return -1; }
        have_op = 1;
        c->op = op;
        c->speed = speed;
    }
    return 0;
}

uint32_t stty_rate(const struct termios *t)
{
    if (t->c_ospeed) return t->c_ospeed;
    speed_t code = t->c_cflag & CBAUD;
    for (size_t i = 0; i < sizeof(k_speeds) / sizeof(k_speeds[0]); i++)
        if (k_speeds[i].code == code) return k_speeds[i].rate;
    return 0;
}

static int set_speed(struct termios *t, uint32_t rate, char *err, size_t errn)
{
    (void)err;
    (void)errn;
    speed_t code = 0;
    for (size_t i = 0; i < sizeof(k_speeds) / sizeof(k_speeds[0]); i++)
        if (k_speeds[i].rate == rate) code = k_speeds[i].code;
    if (code) return cfsetspeed(t, code);
#ifdef BOTHER
    t->c_cflag = (t->c_cflag & ~(tcflag_t)(CBAUD | CIBAUD)) | BOTHER;
    t->c_ispeed = t->c_ospeed = rate;
    return 0;
#else
    char r[16];
    snprintf(r, sizeof(r), "%u", (unsigned)rate);
    say(err, errn, "cannot set speed %s on this line", r);
    return -1;
#endif
}

static void default_chars(struct termios *t)
{
    t->c_cc[VINTR] = 3;
    t->c_cc[VQUIT] = 28;
    t->c_cc[VERASE] = 127;
    t->c_cc[VKILL] = 21;
    t->c_cc[VEOF] = 4;
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;
}

int stty_apply(struct termios *t, const stty_cmd_t *c, char *err, size_t errn)
{
    switch (c->op) {
    case STTY_SPEED:
        return set_speed(t, c->speed, err, errn);
    case STTY_RAW:
        t->c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | IGNPAR | PARMRK | INPCK | ISTRIP | INLCR |
                                  IGNCR | ICRNL | IXON | IXOFF | IXANY | IMAXBEL);
        t->c_oflag &= ~(tcflag_t)OPOST;
        t->c_lflag &= ~(tcflag_t)(ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK | ECHONL);
        t->c_cc[VMIN] = 1;
        t->c_cc[VTIME] = 0;
        return 0;
    case STTY_SANE:
        t->c_iflag = (t->c_iflag & ~(tcflag_t)(IGNBRK | IGNPAR | PARMRK | INPCK | ISTRIP | INLCR | IGNCR)) |
                     BRKINT | ICRNL | IXON | IMAXBEL;
        t->c_oflag |= OPOST | ONLCR;
        t->c_lflag |= ISIG | ICANON | IEXTEN | ECHO | ECHOE | ECHOK;
        t->c_cflag |= CREAD;
        default_chars(t);
        return 0;
    default:
        return 0;
    }
}

typedef struct { const char *name; tcflag_t bit; } flag_t;

static const flag_t k_cflags[] = {
    { "parenb", PARENB }, { "parodd", PARODD }, { "hupcl", HUPCL }, { "cstopb", CSTOPB },
    { "cread", CREAD }, { "clocal", CLOCAL }, { "crtscts", CRTSCTS },
};
static const flag_t k_iflags[] = {
    { "ignbrk", IGNBRK }, { "brkint", BRKINT }, { "ignpar", IGNPAR }, { "parmrk", PARMRK },
    { "inpck", INPCK }, { "istrip", ISTRIP }, { "inlcr", INLCR }, { "igncr", IGNCR },
    { "icrnl", ICRNL }, { "ixon", IXON }, { "ixoff", IXOFF }, { "imaxbel", IMAXBEL },
};
static const flag_t k_oflags[] = { { "opost", OPOST }, { "onlcr", ONLCR } };
static const flag_t k_lflags[] = {
    { "isig", ISIG }, { "icanon", ICANON }, { "iexten", IEXTEN }, { "echo", ECHO },
    { "echoe", ECHOE }, { "echok", ECHOK },
};

typedef struct { char *out; size_t n; size_t len; } sink_t;

static void add(sink_t *s, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void add(sink_t *s, const char *fmt, ...)
{
    if (s->len >= s->n) return;
    __builtin_va_list ap;
    __builtin_va_start(ap, fmt);
    int w = vsnprintf(s->out + s->len, s->n - s->len, fmt, ap);
    __builtin_va_end(ap);
    if (w > 0) s->len += (size_t)w < s->n - s->len ? (size_t)w : s->n - s->len - 1;
}

static void add_flags(sink_t *s, tcflag_t value, const flag_t *rows, size_t n)
{
    for (size_t i = 0; i < n; i++)
        add(s, "%s%s ", (value & rows[i].bit) ? "" : "-", rows[i].name);
}

static void add_char(sink_t *s, const char *name, cc_t c)
{
    if (c == 0) add(s, "%s = <undef>; ", name);
    else if (c == 127) add(s, "%s = ^?; ", name);
    else if (c < 32) add(s, "%s = ^%c; ", name, '@' + c);
    else add(s, "%s = %c; ", name, c);
}

int stty_format(const struct termios *t, int all, char *out, size_t n)
{
    sink_t s = { out, n, 0 };
    if (n) out[0] = '\0';
    add(&s, "speed %u baud;", (unsigned)stty_rate(t));
    if (!all) {
        add(&s, " line = %u;\n", (unsigned)t->c_line);
        return (int)s.len;
    }
    add(&s, " rows 0; columns 0; line = %u;\n", (unsigned)t->c_line);
    add_char(&s, "intr", t->c_cc[VINTR]);
    add_char(&s, "quit", t->c_cc[VQUIT]);
    add_char(&s, "erase", t->c_cc[VERASE]);
    add_char(&s, "kill", t->c_cc[VKILL]);
    add_char(&s, "eof", t->c_cc[VEOF]);
    add(&s, "min = %u; time = %u;\n", (unsigned)t->c_cc[VMIN], (unsigned)t->c_cc[VTIME]);

    static const char *const k_size[] = { "cs5", "cs6", "cs7", "cs8" };
    add_flags(&s, t->c_cflag, k_cflags, 3);
    add(&s, "%s ", k_size[(t->c_cflag & CSIZE) >> 4]);
    add_flags(&s, t->c_cflag, k_cflags + 3, sizeof(k_cflags) / sizeof(k_cflags[0]) - 3);
    add(&s, "\n");
    add_flags(&s, t->c_iflag, k_iflags, sizeof(k_iflags) / sizeof(k_iflags[0]));
    add(&s, "\n");
    add_flags(&s, t->c_oflag, k_oflags, sizeof(k_oflags) / sizeof(k_oflags[0]));
    add(&s, "\n");
    add_flags(&s, t->c_lflag, k_lflags, sizeof(k_lflags) / sizeof(k_lflags[0]));
    add(&s, "\n");
    return (int)s.len;
}
