/*
 * SERIAL-RX-01: the operands of `stty`, what each does to a termios, and its Linux text,
 * from the shipped stty_cli.c.
 */
#include "stty_cli.h"
#include "tassert.h"

static int parse(stty_cmd_t *c, char *err, int n, ...)
{
    char *argv[8] = { (char *)"stty" };
    __builtin_va_list ap;
    __builtin_va_start(ap, n);
    for (int i = 0; i < n; i++) argv[i + 1] = __builtin_va_arg(ap, char *);
    __builtin_va_end(ap);
    return stty_parse(n + 1, argv, c, err, 96);
}

static struct termios line(uint32_t rate, speed_t code)
{
    struct termios t;
    memset(&t, 0, sizeof(t));
    t.c_cflag = code | CS8 | CREAD | CLOCAL;
    t.c_ispeed = t.c_ospeed = rate;
    return t;
}

int main(void)
{
    stty_cmd_t c;
    char err[96] = "";

    CHECK_INT(parse(&c, err, 0), 0);
    CHECK_INT(c.op, STTY_SHOW);
    CHECK_INT(parse(&c, err, 1, "-a"), 0);
    CHECK_INT(c.op, STTY_ALL);
    CHECK_INT(parse(&c, err, 1, "raw"), 0);
    CHECK_INT(c.op, STTY_RAW);
    CHECK_INT(parse(&c, err, 1, "sane"), 0);
    CHECK_INT(c.op, STTY_SANE);
    CHECK_INT(parse(&c, err, 1, "460800"), 0);
    CHECK_INT(c.op, STTY_SPEED);
    CHECK_INT(c.speed, 460800);
    CHECK_INT(parse(&c, err, 3, "-F", "/dev/uart0", "115200"), 0);
    CHECK_STR(c.device, "/dev/uart0");
    CHECK_INT(c.speed, 115200);

    CHECK_INT(parse(&c, err, 1, "-x"), -1);
    CHECK_STR(err, "invalid option -- 'x'");
    CHECK_INT(parse(&c, err, 1, "icanon"), -1);
    CHECK_STR(err, "invalid argument 'icanon'");
    CHECK_INT(parse(&c, err, 1, "12ab"), -1);
    CHECK_INT(parse(&c, err, 1, "0"), -1);
    CHECK_INT(parse(&c, err, 1, "9999999"), -1);
    CHECK_INT(parse(&c, err, 1, "-F"), -1);
    CHECK_INT(parse(&c, err, 2, "raw", "sane"), -1);

    struct termios t = line(115200, B115200);
    CHECK_INT(stty_rate(&t), 115200);
    parse(&c, err, 1, "460800");
    CHECK_INT(stty_apply(&t, &c, err, sizeof(err)), 0);
    CHECK_INT(stty_rate(&t), 460800);
    CHECK_INT(t.c_ospeed, 460800);
    CHECK(t.c_cflag & CS8);

    t.c_lflag = ISIG | ICANON | ECHO;
    t.c_iflag = ICRNL | IXON;
    t.c_oflag = OPOST;
    parse(&c, err, 1, "raw");
    CHECK_INT(stty_apply(&t, &c, err, sizeof(err)), 0);
    CHECK_INT(t.c_lflag & (ISIG | ICANON | ECHO), 0);
    CHECK_INT(t.c_iflag & (ICRNL | IXON), 0);
    CHECK_INT(t.c_oflag & OPOST, 0);
    parse(&c, err, 1, "sane");
    CHECK_INT(stty_apply(&t, &c, err, sizeof(err)), 0);
    CHECK((t.c_lflag & (ISIG | ICANON | ECHO)) == (ISIG | ICANON | ECHO));
    CHECK_INT(t.c_cc[VINTR], 3);

    char text[640];
    t = line(115200, B115200);
    int n = stty_format(&t, 0, text, sizeof(text));
    CHECK_STR(text, "speed 115200 baud; line = 0;\n");
    CHECK_INT(n, (int)strlen(text));

    t.c_lflag = ISIG | ICANON;
    t.c_cc[VINTR] = 3;
    t.c_cc[VERASE] = 127;
    n = stty_format(&t, 1, text, sizeof(text));
    CHECK(strstr(text, "speed 115200 baud; rows 0; columns 0; line = 0;\n") == text);
    CHECK(strstr(text, "intr = ^C;") != NULL);
    CHECK(strstr(text, "erase = ^?;") != NULL);
    CHECK(strstr(text, "eol") == NULL);
    CHECK(strstr(text, "cs8 ") != NULL);
    CHECK(strstr(text, "-parenb ") != NULL);
    CHECK(strstr(text, "cread ") != NULL);
    CHECK(strstr(text, "isig icanon iexten") == NULL);
    CHECK(strstr(text, "isig icanon -iexten -echo") != NULL);
    CHECK_INT(n, (int)strlen(text));

    n = stty_format(&t, 1, text, 40);
    CHECK(n < 40);
    CHECK_INT(n, (int)strlen(text));

    return t_report("test_stty_cli");
}
