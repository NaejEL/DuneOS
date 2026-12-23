#include "tassert.h"
#include "i2cdetect_cli.h"

#include <string.h>

static char g_out[2048];

static int present(void *ctx, int addr)
{
    (void)ctx;
    return addr == 0x34 || addr == 0x51;
}

static void say(const char *line, void *ctx)
{
    (void)ctx;
    strcat(g_out, line);
    strcat(g_out, "\n");
}

int main(void)
{
    i2cdetect_args_t a;
    const char *why;

    char *ok[] = { "i2cdetect", "-y", "0" };
    CHECK_INT(i2cdetect_parse(3, ok, &a, &why), 0);
    CHECK_INT(a.bus, 0);

    char *noy[] = { "i2cdetect", "1" };
    CHECK_INT(i2cdetect_parse(2, noy, &a, &why), 1);
    CHECK_STR(why, "use -y (interactive confirmation not supported)");

    char *nobus[] = { "i2cdetect", "-y" };
    CHECK_INT(i2cdetect_parse(2, nobus, &a, &why), 1);
    char *badbus[] = { "i2cdetect", "-y", "x" };
    CHECK_INT(i2cdetect_parse(3, badbus, &a, &why), 1);
    char *flag[] = { "i2cdetect", "-z", "0" };
    CHECK_INT(i2cdetect_parse(3, flag, &a, &why), 'z');
    CHECK(why == NULL);

    char *lst[] = { "i2cdetect", "-l" };
    CHECK_INT(i2cdetect_parse(2, lst, &a, &why), 0);
    CHECK(a.list);

    g_out[0] = '\0';
    i2cdetect_grid(present, NULL, say);
    const char *want =
        "     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\n"
        "00:          -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "10: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "20: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "30: -- -- -- -- 34 -- -- -- -- -- -- -- -- -- -- --\n"
        "40: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "50: -- 51 -- -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "60: -- -- -- -- -- -- -- -- -- -- -- -- -- -- -- --\n"
        "70: -- -- -- -- -- -- -- --\n";
    CHECK_STR(g_out, want);

    return t_report("test_i2cdetect_cli");
}
